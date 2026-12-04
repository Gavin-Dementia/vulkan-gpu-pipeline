# Phase 25 — Ray-Traced Shadows Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a runtime "Shadows: Shadow map / Ray traced" choice. Ray traced mode replaces the shadow-map term with one hard shadow ray per pixel. It keeps `calcShadow()` as the fallback wherever RT and raster disagree about the visible surface.

**Architecture:**
- A second RT pipeline (`rtShadow.*`) runs in the existing `RayTracingPass`.
  - Raygen traces a primary ray. Closest-hit reads the hit triangle's vertices through buffer device addresses (a 3-entry geometry table, one per LOD) and returns the geometric normal and hit distance.
  - Raygen then traces a shadow ray toward the light (`TERMINATE_ON_FIRST_HIT | SKIP_CLOSEST_HIT`; the second miss shader marks the pixel lit).
  - Output goes to the existing RT image: R = visibility (0/1), G = primary hit distance.
- `pbr.glsl` gains `sceneShadow()`. It `texelFetch`es the RT image at `gl_FragCoord`, compares G with the fragment's own camera distance, and uses RT visibility only when they agree. Otherwise it calls `calcShadow()`.
- The RT image becomes binding 3 of the IBL set (set 1), so it must exist even without RT support.

**Tech Stack:** C++17, Vulkan 1.3, `VK_KHR_ray_tracing_pipeline`, GLSL 460 + `GL_EXT_ray_tracing` + `GL_EXT_buffer_reference2`, glslc `--target-env=vulkan1.3`, ImGui.

**Spec:** `docs/superpowers/specs/2026-12-04-ray-tracing-gi-design.md` (Phase 25). The Phase 25 detailed design was approved in conversation on 2026-12-04 and is summarised under Architecture above.

## Global Constraints

- The default stays **Shadow map**. With the default settings, the rendered frame must be pixel-identical to the pre-Phase-25 build.
- On a GPU without RT, or with `RENDERER_DISABLE_RT=1`, the RT shadows option is disabled in the UI and `scene.shadowParams.w` stays 0. No RT objects are used.
- `SceneData` stays 128 bytes. The toggle uses the free slot `shadowParams.w` (1.0 = RT shadows active this frame).
- No `sed -i` on sources. Working copies are CRLF and MSVC under cp950 mis-parses LF after full-width characters. Edit with the Edit tool or binary-safe scripts.
- New `.cpp` files go into the `VULKAN_RAYTRACING_SRC` list in `CMakeLists.txt`. New `.rgen/.rmiss/.rchit` files go into `SHADER_SRC`.
- Every new HOST_VISIBLE buffer is also HOST_COHERENT (`VulkanBuffer` maps it persistently).
- Verification gate per task:
  - `cmake --build build --config Debug` exits 0;
  - the app runs from `build/bin` with zero validation-layer lines on stdout, in both RT-on and `RENDERER_DISABLE_RT=1` modes;
  - the task's visual check passes.
- `instanceCustomIndex` encoding (new): bits 0–15 = object index (grid 0..342, projectile 343); bits 16–17 = BLAS LOD (0 grid, 2 projectile).

## Review Focus

1. **Silhouette mismatch.** Raster draws LOD1/LOD2 where the TLAS uses LOD0. Edge pixels must fall back to `calcShadow()` and must not show wrong RT shadow speckles. Task 4 visual check: zoom out until LOD2 is active, then compare the edges with RT on and off.
2. **Window / viewport resize.** The RT image is recreated, so IBL set binding 3 must be rewritten. Otherwise the frame samples a destroyed view (validation error). Task 2 check: resize with RT shadows on.
3. **No-RT path.** IBL set binding 3 must still point to a valid image (the RT image is created unconditionally), and the UI option must be greyed out. Task 2 / Task 5 check: run with `RENDERER_DISABLE_RT=1`.
4. **Projectile.** It uses LOD2 geometry in the table (customIndex bits 16–17). Its shadow must land on the grid, and the projectile itself must be shadowed correctly. Task 3 / Task 4 check: fire a projectile with RT shadows on.
5. **Both RT views on at once.** The shadow pipeline takes precedence. The RT Debug window then shows the shadow buffer (red = lit, green = distance), and raster never reads debug colours as visibility. Task 5 check: enable both, then toggle each.

---

### Task 1: Generalise the RT pipeline (N miss shaders, configurable push size) and add the geometry table

**Files:**
- Modify: `include/vulkan/raytracing/VulkanRayTracingPipeline.h`, `src/vulkan/raytracing/VulkanRayTracingPipeline.cpp`
- Modify: `include/vulkan/raytracing/RayTracingDescriptor.h`, `src/vulkan/raytracing/RayTracingDescriptor.cpp`
- Modify: `src/vulkan/VulkanContext.cpp` (`makeRtInstance` customIndex encoding, rtDebug create call, geometry-table buffer), `include/vulkan/VulkanContext.h`
- Modify: `shaders/rtDebug.rchit`

**Interfaces:**
- Produces:
  - `void VulkanRayTracingPipeline::create(const VulkanDevice&, VkDescriptorSetLayout, const char* rgenPath, const std::vector<const char*>& missPaths, const char* rchitPath, uint32_t pushConstantSize)`. Groups are raygen, then miss[0..n-1], then hit. The miss region has stride `regionSize` and size `regionSize * n`, and the SBT size grows to match. The push range covers RAYGEN only.
  - `struct RtShadowPush { glm::mat4 invView; glm::mat4 invProj; glm::vec4 lightDir; }` (144 bytes, `static_assert`). Same header as `RtCameraPush`.
  - `struct RtGeometryEntry { VkDeviceAddress vertexAddr; VkDeviceAddress indexAddr; }` (16 bytes) in `RayTracingDescriptor.h`.
  - `RayTracingDescriptor` binding 2 = `STORAGE_BUFFER`, stage `CLOSEST_HIT`. `update(device, slot, tlas, view, VkBuffer geometryTable, VkDeviceSize size)` writes all 3 bindings.
  - `VulkanContext` member `VulkanBuffer rtGeometryTable_`: 3 × `RtGeometryEntry`, usage STORAGE, HOST_VISIBLE|COHERENT, filled once from `lods_[i]` addresses.
  - `makeRtInstance` customIndex = `objectIndex | (lod << 16)`.

- [ ] **Step 1:** Change `create()` to the new signature. Pass `{ rmiss }` and `sizeof(RtCameraPush)` from the rtDebug call site so behaviour is unchanged.
- [ ] **Step 2:** Add binding 2 plus `RtGeometryEntry`. Create `rtGeometryTable_` in the RT block of `initSceneData()`, destroy it alongside the TLAS, and pass it to `update()`.
- [ ] **Step 3:** Encode the LOD in customIndex: grid `i | (0 << 16)`, projectile `OBJECT_COUNT | (2 << 16)`. In `rtDebug.rchit`, use `gl_InstanceCustomIndexEXT & 0xFFFF` for both the hash and the `== 343` test.
- [ ] **Step 4: Verify.** Build, then run in RT mode with RT Debug on (temporarily default it on, then revert).
  - Expected: identical colours to Phase 24, the projectile white, 0 validation errors.
  - Also run `RENDERER_DISABLE_RT=1`: 0 errors.
- [ ] **Step 5: Commit** `refactor(rt): N-miss pipelines, geometry table, LOD in instance custom index`.

### Task 2: RT image always exists and is bound as IBL set binding 3

**Files:**
- Modify: `include/vulkan/descriptor/IBLDescriptor.h`, `src/vulkan/descriptor/IBLDescriptor.cpp`
- Modify: `src/vulkan/VulkanContext.cpp` (`initEnvironment`, RT block in `initSceneData`, `resizeSceneTarget`)
- Modify: `shaders/common/pbr.glsl` (declaration only)

**Interfaces:**
- Consumes: `VulkanRtImage::view()/sampler()` (Phase 24).
- Produces:
  - `IBLDescriptor::create(..., VkImageView rtImageView, VkSampler rtImageSampler)`: binding 3, `COMBINED_IMAGE_SAMPLER`, FRAGMENT, layout `SHADER_READ_ONLY_OPTIMAL`.
  - `void IBLDescriptor::updateRtImage(VkDevice, VkImageView, VkSampler)`.
  - GLSL `layout(set = 1, binding = 3) uniform sampler2D rtShadowImage;`

- [ ] **Step 1:** Move `rtImage_.create(...)` out of the `rayTracingSupported()` block and into `initEnvironment()`, before `iblDescriptor_.create`. It is unconditional because it needs no RT extension. First confirm that `sceneColorTarget_` is created before `initEnvironment()` runs (it is called from `initCore()`, VulkanContext.cpp:175). If it is not, create the RT image at the scene extent wherever that is first known, ahead of IBL.
- [ ] **Step 2:** Make the destroy order and `resizeSceneTarget()` unconditional for `rtImage_`. After recreating it, call `iblDescriptor_.updateRtImage(...)`, and rewrite `rtDescriptor_` only when `rtReady_`.
- [ ] **Step 3:** Add the GLSL declaration to `pbr.glsl`. Nothing reads it yet.
- [ ] **Step 4: Verify.** Build and run in RT mode and in `RENDERER_DISABLE_RT=1`.
  - Expected: the image is unchanged and there are 0 validation errors.
  - Resize the window and drag the Viewport panel edge with RT Debug on: 0 errors.
- [ ] **Step 5: Commit** `feat(rt): RT image always allocated, bound as IBL set binding 3`.

### Task 3: RT shadow pipeline and shaders

**Files:**
- Create: `shaders/rtShadow.rgen`, `shaders/rtShadow.rmiss` (primary miss), `shaders/rtShadowOcclusion.rmiss` (shadow miss), `shaders/rtShadow.rchit`
- Modify: `CMakeLists.txt` (`SHADER_SRC`)
- Modify: `include/vulkan/VulkanContext.h`, `src/vulkan/VulkanContext.cpp` (`rtShadowPipeline_` create/destroy; `rtShadowsEnabled()` / `setRtShadowsEnabled(bool)`, default `false`)
- Modify: `src/vulkan/frame/FrameRenderer.cpp` (`recordRayTracingPass` gating + pipeline choice; RayTracingPass lambda pushes `RtShadowPush` when shadows are on)

**Interfaces:**
- Consumes: Task 1 `create()` overload, `RtShadowPush`, binding 2 geometry table, customIndex encoding.
- Produces:
  - `VulkanContext::rtShadowPipeline()`, `rtShadowsEnabled()`, `setRtShadowsEnabled(bool)`.
  - RT image contents when shadows are on: `R` = 1 lit / 0 occluded; `G` = primary hit distance along the normalised ray (0 on miss); `B` = 0; `A` = 1.

Shader contract (the part the signatures don't pin down):
- Primary payload (location 0): `struct { float t; vec3 n; }`.
  - `rtShadow.rchit`: picks the geometry entry `(gl_InstanceCustomIndexEXT >> 16) & 3`. Reads 3 `uint` indices at `gl_PrimitiveID * 3`, and positions at offset 0 with stride 32 bytes (`sizeof(Vertex)`: vec3 pos, vec3 normal, vec2 uv). Computes the object-space face normal and transforms it with `gl_ObjectToWorldEXT` (normal = `normalize(cross(...))` via the inverse-transpose of its 3×3; uniform scale makes the plain 3×3 acceptable). Writes `t = gl_HitTEXT`.
  - `rtShadow.rmiss`: writes `t = -1`.
- Shadow payload (location 1): `float visible`. Raygen sets it to 0 before tracing. `rtShadowOcclusion.rmiss` (miss index 1) sets it to 1.
- `rtShadow.rgen`:
  - On a primary miss, writes `(1, 0, 0, 1)`.
  - Otherwise it flips `n` to face the camera ray (`dot(n, dir) > 0 → -n`). It traces the shadow ray from `hit + n * 0.01` toward `-lightDir.xyz` with tMin 0.001, tMax 1000 and flags `gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsSkipClosestHitShaderEXT | gl_RayFlagsOpaqueEXT`, using miss index 1 and sbtRecordOffset 0.
  - If `dot(n, -lightDir) <= 0` (facing away from the light), it writes visible = 0 without tracing.
- Pass gating: the pass runs when `rtReady && (rtDebugEnabled || rtShadowsEnabled)`. If `rtShadowsEnabled` it binds `rtShadowPipeline_` and pushes `RtShadowPush{invView, invProj, scene lightDirection}`; otherwise it binds `rtDebugPipeline_` as before.
- At RT init, `rtShadowPipeline_` is created only if `maxPushConstantsSize >= sizeof(RtShadowPush)`. Otherwise RT shadows stay unavailable (`[RT] shadows unavailable: push constant limit`).

- [ ] **Step 1:** Write the 4 shaders and add them to `SHADER_SRC`. Build; glslc must compile all 4 with no errors.
- [ ] **Step 2:** Create and destroy `rtShadowPipeline_` with `{ "shaders/compiled/rtShadow.rmiss.spv", "shaders/compiled/rtShadowOcclusion.rmiss.spv" }` and `sizeof(RtShadowPush)`. Add the accessors and the gating/pipeline choice in `FrameRenderer`.
- [ ] **Step 3: Verify.** Temporarily default `rtShadowsEnabled_ = true` together with RT Debug on, run, and screenshot the RT Debug window.
  - Expected: black where the ground/monkeys are shadowed, red where lit, and the green channel growing with distance.
  - Fire a projectile: its shadow appears in the buffer.
  - 0 validation errors.
  - Revert the temporary default.
- [ ] **Step 4: Commit** `feat(rt): ray-traced shadow pipeline (primary + occlusion ray)`.

### Task 4: Raster consumes RT shadows with a silhouette fallback

**Files:**
- Modify: `shaders/common/pbr.glsl`, `shaders/triangle.frag`, `shaders/triangle_refractive.frag`
- Modify: `src/vulkan/frame/FrameRenderer.cpp` (write `scene.shadowParams.w`)

**Interfaces:**
- Consumes: Task 2 binding 3, Task 3 image contents.
- Produces: GLSL `float sceneShadow(vec4 lightSpacePos, vec3 N, vec3 L, vec3 worldPos)`. It replaces the `calcShadow(...)` call in both fragment shaders (same arguments plus `fragWorldPos`).

Algorithm (pins the tolerance):
```glsl
if (scene.shadowParams.w < 0.5) return calcShadow(lightSpacePos, N, L);
vec4 rt = texelFetch(rtShadowImage, ivec2(gl_FragCoord.xy), 0);
float d = length(worldPos - scene.cameraPos.xyz);
if (rt.g <= 0.0 || abs(rt.g - d) > 0.02 * d + 0.05) return calcShadow(lightSpacePos, N, L);
return rt.r;   // same convention as calcShadow: 1 = lit
```
`calcShadow()` already returns 1 = lit (it is the PCF lit fraction, `litSum / 9.0`), so `rt.r` is used as-is.

- [ ] **Step 1:** Set `shadowParams.w = (context->rtReady() && context->rtShadowsEnabled()) ? 1.0f : 0.0f` where `shadowParams` is filled (FrameRenderer.cpp ~353).
- [ ] **Step 2:** Add `sceneShadow()` and switch both fragment shaders to it.
- [ ] **Step 3: Verify.** Build, run, take a default-mode screenshot, and compare it to a pre-change screenshot. They must be identical (Global Constraint).
  - Temporarily enable RT shadows and screenshot: shadows sit in the same places as with the shadow map, with sharper edges.
  - Zoom out until LOD2 is used: no speckles on silhouettes.
  - Fire a projectile.
  - 0 validation errors. Revert the temporary default.
- [ ] **Step 4: Commit** `feat(rt): raster uses RT shadow visibility with shadow-map fallback`.

### Task 5: UI toggle, docs

**Files:**
- Modify: `src/vulkan/frame/FrameRenderer.cpp` ("Lighting" window, ~line 917)
- Modify: `docs/architecture.md`, `docs/TECHNICAL_NOTES.md` (new §49), `docs/roadmap.md` (Phase 25 entry → Complete), `README.md` (feature row / controls)

- [ ] **Step 1:** In the "Lighting" window, add a `Combo("Shadows", {"Shadow map", "Ray traced"})` bound to `rtShadowsEnabled`.
  - When `!rtReady()`, wrap it in `ImGui::BeginDisabled()` and show the same reason text as the RT Debug window (env-disabled vs unsupported).
  - When both RT Debug and RT shadows are on, the RT Debug window shows the caption "Showing RT shadow buffer (R = lit, G = distance)".
- [ ] **Step 2: Verify the five Review Focus lines** by hand or with synthetic input. Use these checks:
  - default frame identical;
  - switching to Ray traced moves no shadows;
  - LOD2 silhouettes are clean;
  - the projectile casts and receives shadows;
  - resize with RT shadows on;
  - `RENDERER_DISABLE_RT=1` greys the option out;
  - both views on.
  - 0 validation errors throughout. Record the GPU ms for the Ray Tracing row in RT shadows mode.
- [ ] **Step 3: Docs.**
  - TECHNICAL_NOTES §49 covers: the design (primary ray instead of a G-buffer), the distance-agreement fallback and its tolerance, the customIndex encoding, the geometry table, IBL binding 3 and why the RT image is unconditional, the hard-shadow limitation (soft shadows deferred to Phase 27), and the measured cost.
  - Update the architecture module/pipeline sections, the roadmap Phase 25 entry, and the README.
- [ ] **Step 4: Commit** `feat(rt): Shadows mode toggle; docs for Phase 25`.
