# Phase 26 — One-Bounce Ray-Traced Diffuse GI Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a runtime "Indirect diffuse: IBL irradiance / Ray traced (1 bounce)" choice. Ray traced mode replaces the irradiance-cubemap term of the ambient light with a per-pixel, per-frame one-bounce estimate. A toggleable, colored ground plane makes the bounce light visible.

**Architecture:**
- **Ground plane** (`GroundPlane`, new): a static quad drawn in raster (opaque `pipeline_`, not culled, not drawn into the shadow map) and, when RT is ready, added to the TLAS through its own BLAS. Toggle "Ground plane" defaults **off**.
- **Geometry table** grows from 3 to 4 entries. Entry 3 is the plane. The closest-hit shader already selects the entry from `instanceCustomIndex` bits 16–17; it now also returns that index as a material slot in the payload.
- **GI pipeline** (`rtGI.rgen`, new raygen; reuses `rtShadow.rchit`, `rtShadow.rmiss` (miss 0), `rtShadowOcclusion.rmiss` (miss 1)):
  - It traces a primary ray, then N cosine-weighted bounce rays from the primary hit.
  - A bounce ray that misses samples `environmentCubemap_`.
  - A bounce ray that hits returns `albedo_b * (sunRadiance * max(n_b·L, 0) * visibility / π + irradianceMap(n_b))`. Visibility comes from a shadow ray from the bounce point.
  - It writes the result to a new image `rtGiImage_` (RGBA16F): rgb = mean of the N samples, a = primary hit distance (0 on miss).
- **Raster:** `pbr.glsl` gains `sceneIrradiance()`. It returns the RT GI value where the RT primary hit distance agrees with the fragment's own distance. It falls back to `irradianceMap` elsewhere, using the same agreement test as `sceneShadow()`, factored into one helper. Both lit fragment shaders use it in place of `texture(irradianceMap, N)`. Specular IBL is unchanged.

**Tech Stack:** C++17, Vulkan 1.3, `VK_KHR_ray_tracing_pipeline`, GLSL 460 + `GL_EXT_ray_tracing` + `GL_EXT_buffer_reference2`, glslc `--target-env=vulkan1.3`, ImGui.

**Spec:** `docs/superpowers/specs/2026-12-04-ray-tracing-gi-design.md` (Phase 26). Builds on Phase 25 (`docs/superpowers/plans/2026-12-04-ray-tracing-phase25-shadows.md`, `docs/TECHNICAL_NOTES.md` §49).

## Global Constraints

- Defaults stay **Ground plane off**, **Indirect diffuse: IBL irradiance**, **Shadows: Shadow map**. With default settings the frame must be pixel-identical to the pre-Phase-26 build (`tools/verify` `-StartPaused` A/B, `diff-shots.py --viewport` exit 0).
- Without RT, or with `RENDERER_DISABLE_RT=1`: the RT GI option is disabled in the UI, `SceneData.lightDirection.w` stays 0, and no RT objects are used. The ground plane still works in raster.
- `SceneData` stays 128 bytes. The GI flag uses the free slot `lightDirection.w`: 0 = off, 1 = RT GI active this frame, 2 = active + tint GI fallback pixels cyan.
- Irradiance convention: `irradianceMap` stores `(1/π)∫L cosθ dω`, so the raster ambient is `kD * irradiance * albedo`. The RT GI image must store the same quantity. With cosine-weighted sampling (pdf = cosθ/π) the estimator is the plain mean of incoming radiance over the samples.
- No `sed -i` on sources (CRLF + cp950 trap). Use the Edit tool or binary-safe scripts.
- New `.cpp` files go into the explicit `set(...)` lists in `CMakeLists.txt`. New shader files go into `SHADER_SRC`.
- Every new HOST_VISIBLE buffer is also HOST_COHERENT.
- Each **commit** step needs the user's approval at that moment. Earlier approval doesn't carry over.
- Verification gate per task:
  - `cmake --build build --config Debug` exits 0;
  - `tools/verify/run-app.ps1` exits 0 (zero validation lines) both normally and with `-DisableRt`;
  - the task's visual check passes.
- `instanceCustomIndex` encoding: bits 0–15 = object index (grid 0..342, projectile 343, ground plane 344); bits 16–17 = geometry-table entry / material slot (0 grid, 2 projectile, 3 ground plane).

## Review Focus

1. **GI and RT shadows on together, or either one alone.** The two pipelines write different images in the same pass. Neither may depend on the other's output, and the RT image's barriers must still be correct when only GI runs. Task 4 check: all four on/off combinations, plus RT Debug on.
2. **Silhouette / LOD mismatch.** Raster draws LOD1/2 where the TLAS uses LOD0. Edge pixels must fall back to `irradianceMap` rather than pick up GI from another surface. Task 5 check: force LOD2 with the threshold sliders and use "Show GI fallback (cyan)".
3. **Window / viewport resize.** `rtGiImage_` is recreated. IBL binding 4, RT binding 3, and the RT Debug ImGui texture must all be rewritten, or the frame samples a destroyed view. Task 3 check: resize with GI on.
4. **Blast scatter below the plane.** Blasted instances can end up under or through the plane. Rendering must stay valid with no NaNs or black patches, and RT must still agree with raster. Task 5 check: fire into the grid with the plane and GI on.
5. **Light below the plane.** With "Shadows: Ray traced", the plane now occludes the sun for everything above it, while the shadow map (plane not drawn into it) doesn't. That difference is expected and documented, not a bug. It must not crash or produce NaNs. Task 5 check: set Direction.y > 0.

---

### Task 1: Ground plane in raster (toggle, default off)

**Files:**
- Create: `include/vulkan/resource/GroundPlane.h`, `src/vulkan/resource/GroundPlane.cpp`
- Modify: `CMakeLists.txt` (`VULKAN_RESOURCE_SRC`)
- Modify: `include/vulkan/VulkanContext.h`, `src/vulkan/VulkanContext.cpp` (own a `GroundPlane`, create after `projectileDescriptor_`, destroy alongside it)
- Modify: `src/vulkan/frame/FrameRenderer.cpp` (draw in GeometryPass; "Lighting" window UI)

**Interfaces:**
- Produces:
  - `class GroundPlane` with:
    - `void create(const VulkanDevice&, VkCommandPool, VkQueue, VkBufferUsageFlags meshUsage, Material&, VkBuffer sceneDataBuffer, VkImageView shadowView, VkSampler shadowSampler)`;
    - `void destroy(const VulkanDevice&)`;
    - `void record(VkCommandBuffer, VkPipelineLayout, const glm::mat4& view, const glm::mat4& proj, const glm::vec3& albedo)`. It updates its own UBO (identity model), binds its set 0, pushes `MaterialPushConstants{ vec4(albedo, 1), vec4(0.0, 0.9, 0.0 /*no textures*/, 1.0) }`, binds its mesh plus its instance buffer, and issues `vkCmdDrawIndexed`.
    - Accessors `vertexBuffer()`, `indexBuffer()`, `vertexCount()`, `indexCount()` (used by Task 2).
  - Constants in `GroundPlane.h`: `kGroundY = -11.0f` (grid bottom is −9 plus about one monkey radius, plus margin) and `kGroundHalfExtent = 40.0f`.
  - Mesh: 4 `Vertex`es at y = 0, normal (0,1,0), UVs 0..1; 6 `uint32_t` indices. The instance buffer holds one `InstanceData{ vec4(0, kGroundY, 0, 0) }` (written once, HOST_VISIBLE|COHERENT, VERTEX usage). `meshUsage` is the same `rtMeshUsage` the LOD meshes get, so Task 2 can build a BLAS from it.
  - `VulkanContext`:
    - `GroundPlane& groundPlane()`;
    - `bool groundPlaneEnabled() const` / `void setGroundPlaneEnabled(bool)` (default `false`);
    - `glm::vec3 groundAlbedo() const` / `void setGroundAlbedo(glm::vec3)` (default `{0.8f, 0.25f, 0.2f}`, red clay, so color bleeding onto the white monkeys is obvious).

- [ ] **Step 1:** Write `GroundPlane`, add it to `VULKAN_RESOURCE_SRC`, and create/destroy it in `VulkanContext`. Its UBO and descriptor follow the projectile's pattern (`VulkanContext.cpp:126-140`): a separate UBO, because one mutable UBO can't hold two model matrices in one command buffer. Build: exit 0.
- [ ] **Step 2:** In GeometryPass, right after the skybox draw and before any grid bucket, when `groundPlaneEnabled()`:
  - bind `context->pipeline()` (always opaque, whatever transparency or refraction mode is active);
  - bind IBL set 1;
  - call `groundPlane().record(...)` with `ubo.view`/`ubo.proj`.
  The grid buckets rebind their own pipelines, so nothing downstream changes. Do **not** draw it in ShadowPass: it only receives shadows, and drawing it there would self-shadow it.
- [ ] **Step 3:** "Lighting" window, below the Shadows combo: add a `Checkbox("Ground plane")`, and while it is on, a `ColorEdit3("Ground albedo")`.
- [ ] **Step 4: Verify.**
  - Pixel A/B with defaults against a pre-change build (`-StartPaused`, `diff-shots.py --viewport`): exit 0.
  - With the plane on: a large red-clay floor under the grid, the grid's shadow-map shadow on it, 0 validation lines. Also with `-DisableRt`: 0 lines.
- [ ] **Step 5: Commit** (ask first) `feat(scene): toggleable ground plane (raster)`.

### Task 2: Ground plane in the TLAS; material slot in the primary payload

**Files:**
- Modify: `include/vulkan/resource/GroundPlane.h`, `src/vulkan/resource/GroundPlane.cpp` (own a `VulkanBlas`, built only when RT is supported)
- Modify: `src/vulkan/VulkanContext.cpp` (`tlas_.create` capacity `OBJECT_COUNT + 2`; geometry table 4 entries; `buildRtInstances()` appends the plane; every `3 * sizeof(RtGeometryEntry)` becomes `kRtGeometryEntries * sizeof(RtGeometryEntry)`)
- Modify: `include/vulkan/raytracing/RayTracingDescriptor.h` (`constexpr uint32_t kRtGeometryEntries = 4;`)
- Modify: `shaders/rtShadow.rchit`, `shaders/rtShadow.rmiss`, `shaders/rtShadow.rgen`, `shaders/rtDebug.rchit`

**Interfaces:**
- Consumes: Task 1 `GroundPlane` accessors, `kGroundY`, `VulkanContext::groundPlaneEnabled()`.
- Produces:
  - `VkDeviceAddress GroundPlane::blasAddress() const` (0 without RT).
  - Geometry table `[3] = { plane vertex addr, plane index addr }`.
  - Plane TLAS instance (only while `groundPlaneEnabled()`): transform `translate(0, kGroundY, 0)`, customIndex `(OBJECT_COUNT + 1) | (3u << 16)`.
  - `PrimaryPayload` gains a 4th member `uint slot` (= the geometry-table entry index). The struct must be identical in `rtShadow.rgen`, `.rchit` and `.rmiss`; the miss shader writes `slot = 0`.

- [ ] **Step 1:** Make the C++ changes. The plane BLAS is built with the same `VulkanBlas::build` call as the LODs (4 vertices, 6 indices).
- [ ] **Step 2:** Make the shader changes. `rtShadow.rchit` writes `payload.slot = lod;`. `rtDebug.rchit` renders `(gl_InstanceCustomIndexEXT & 0xFFFF) == 344` as a flat mid-grey, so the plane is easy to tell apart from the hashed instance colors.
- [ ] **Step 3: Verify.** Run with the plane on.
  - RT Debug view: a grey floor lined up with the Viewport's plane; TLAS instances 344 (345 with a projectile in flight).
  - "Shadows: Ray traced": the grid's shadow on the plane matches the shadow-map version in position. With "Show shadow-map fallback (magenta)", the plane interior is not magenta.
  - Plane off: 343 instances.
  - 0 validation lines, also with `-DisableRt`.
- [ ] **Step 4: Commit** (ask first) `feat(rt): ground plane in TLAS, material slot in primary payload`.

### Task 3: GI image + descriptor plumbing (no visible change)

**Files:**
- Modify: `include/vulkan/VulkanContext.h`, `src/vulkan/VulkanContext.cpp` (`rtGiImage_`; `writeRtDescriptors()`; `initEnvironment`, `resizeSceneTarget`, cleanup)
- Modify: `include/vulkan/descriptor/IBLDescriptor.h`, `src/vulkan/descriptor/IBLDescriptor.cpp`
- Modify: `include/vulkan/raytracing/RayTracingDescriptor.h`, `src/vulkan/raytracing/RayTracingDescriptor.cpp`
- Modify: `include/vulkan/frame/FrameRenderer.h`, `src/vulkan/frame/FrameRenderer.cpp` (`rtGiDebugSet_` ImGui texture, registered and re-registered exactly like `rtDebugSet_`)
- Modify: `shaders/common/pbr.glsl` (declaration only)

**Interfaces:**
- Consumes: `VulkanRtImage` (unchanged class), `environmentCubemap_`, `irradianceCubemap_`.
- Produces:
  - `VulkanRtImage rtGiImage_` + accessor `rtGiImage()`. Created unconditionally in `initEnvironment()` next to `rtImage_`, recreated in `resizeSceneTarget()`, destroyed next to `rtImage_`.
  - `IBLDescriptor::create(..., rtImageView, rtImageSampler, VkImageView rtGiView, VkSampler rtGiSampler)`: binding 4, `COMBINED_IMAGE_SAMPLER`, FRAGMENT. `updateRtImage` is replaced by `void updateRtImages(VkDevice, VkImageView rtView, VkSampler rtSampler, VkImageView giView, VkSampler giSampler)`.
  - `RayTracingDescriptor` new bindings:
    - 3 = `STORAGE_IMAGE` (GI output), RAYGEN;
    - 4 = `COMBINED_IMAGE_SAMPLER` environment cube, RAYGEN;
    - 5 = `COMBINED_IMAGE_SAMPLER` irradiance cube, RAYGEN.
    `update()` takes `const RtDescriptorResources&` instead of the positional list:
    `struct RtDescriptorResources { VkAccelerationStructureKHR tlas; VkImageView rtView; VkBuffer geometryTable; VkDeviceSize geometrySize; VkImageView giView; VkImageView envView; VkSampler envSampler; VkImageView irrView; VkSampler irrSampler; };`
  - `void VulkanContext::writeRtDescriptors()` (private): writes both frame slots. It replaces the two duplicated loops (init RT block and `resizeSceneTarget`).
  - GLSL in `pbr.glsl`: `layout(set = 1, binding = 4) uniform sampler2D rtGiImage;`

- [ ] **Step 1:** Make the C++ changes and the declaration. Build: exit 0.
- [ ] **Step 2: Verify.**
  - Defaults pixel A/B: exit 0.
  - With RT Debug on, resize the window and drag the Viewport panel edge: 0 validation lines.
  - Run with `-DisableRt`: 0 lines.
- [ ] **Step 3: Commit** (ask first) `feat(rt): GI output image bound as IBL binding 4 and RT binding 3`.

### Task 4: GI pipeline, shaders, pass gating

**Files:**
- Create: `shaders/rtGI.rgen`
- Modify: `CMakeLists.txt` (`SHADER_SRC`)
- Modify: `include/vulkan/raytracing/VulkanRayTracingPipeline.h` (`RtGiPush`)
- Modify: `include/vulkan/VulkanContext.h`, `src/vulkan/VulkanContext.cpp` (`rtGiPipeline_`, availability, toggles)
- Modify: `src/vulkan/frame/FrameRenderer.cpp` (`recordRayTracingPass` gating + GI image barriers; RayTracingPass lambda; RT Debug window)

**Interfaces:**
- Consumes: Task 2 `PrimaryPayload.slot`, Task 3 RT bindings 3–5, `rtGiImage()`, `rtGiDebugSet_`.
- Produces:
  - `struct RtGiPush { glm::mat4 invView; glm::mat4 invProj; glm::vec4 lightDir; glm::vec4 sunRadiance; glm::vec4 groundAlbedo; glm::uvec4 params; }`, with `static_assert(sizeof(RtGiPush) == 192)`. Fields:
    - `sunRadiance` = rgb `lightColor * lightIntensity`;
    - `groundAlbedo` = rgb of `groundAlbedo()`;
    - `params.x` = frame index (`frameCounter_` truncated);
    - `params.y` = rays per pixel.
  - `VulkanContext`:
    - `rtGiPipeline()`;
    - `bool rtGiAvailable() const` (`rtReady_ && rtGiPipelineReady_`; the pipeline is created only if `maxPushConstantsSize >= sizeof(RtGiPush)`, otherwise log `[RT] GI unavailable: push constant limit`);
    - `rtGiEnabled()` / `setRtGiEnabled(bool)` (default false);
    - `rtGiRaysPerPixel()` / `setRtGiRaysPerPixel(int)` (clamped 1..16, default 4);
    - `rtGiFallbackDebug()` / `setRtGiFallbackDebug(bool)`.
  - `FrameRenderer::rtGiActive()`, the counterpart of `rtShadowsActive()`: `rtGiAvailable() && rtGiEnabled()`.

Shader contract for `rtGI.rgen` (the part the signatures don't pin down):
- Same bindings 0/2 and the same camera ray as `rtShadow.rgen`. It writes binding 3 (`rgba16f image2D giImage`) and samples 4 (`samplerCube envMap`) and 5 (`samplerCube irradianceMap`) with `textureLod(..., 0)`. Raygen has no implicit derivatives.
- Primary miss: store `vec4(0)`.
- Otherwise, for `s` in `0 .. params.y-1`:
  - Draw `u = rand2(pixel, params.x, s)`. Use a PCG hash of `(pixel.x, pixel.y, frame, s)`; the implementer picks the exact hash.
  - Build the bounce direction in the primary normal's frame: `d = cosineHemisphere(primary.n, u)`, i.e. `r = sqrt(u.x)`, `φ = 2πu.y`, local `(r cosφ, r sinφ, sqrt(1-u.x))`.
  - Trace from `primary.origin` (tMin 0.001, tMax 1000, miss index 0, payload location 0).
  - Miss: `L = envMap(d)`.
  - Hit: `a = slotAlbedo(bounce.slot)`, where slot 3 → `pc.groundAlbedo.rgb`, slot 2 → `vec3(0)` (projectile is metallic = 1, so it has no diffuse part), else `vec3(1)` (grid, the same albedo as `gridMat` in GeometryPass). Then `vis` = shadow ray from `bounce.origin` toward `-lightDir` exactly as in `rtShadow.rgen` (skipped, giving 0, when `dot(bounce.n, toLight) <= 0`). Then `L = a * (pc.sunRadiance.rgb * max(dot(bounce.n, toLight), 0) * vis / π + irradianceMap(bounce.n))`.
  - The primary payload must be saved into locals before the bounce traces, because they overwrite it.
- Store `vec4(sum / params.y, primaryT)`.

Pass gating in `FrameRenderer`:
- `recordRayTracingPass` runs when `rtReady && (rtDebugEnabled || rtShadowsActive || rtGiActive)`.
- The `rtGiImage` UNDEFINED→GENERAL→SHADER_READ_ONLY barriers are added only when `rtGiActive()`, with the same stages and access masks as the existing `rtImage` pair (batch both images into one `vkCmdPipelineBarrier` call each way).
- In the lambda:
  - `rtImage`: if `rtShadowsActive()` → shadow pipeline (as today), else if `rtDebugEnabled()` → debug pipeline;
  - then, independently, if `rtGiActive()` → bind `rtGiPipeline_`, push `RtGiPush`, trace.
  The two images are disjoint, so no barrier is needed between the two traces.
- RT Debug window: when `rtGiActive()`, also show `rtGiDebugSet_` under "GI buffer (raw HDR rgb)".

- [ ] **Step 1:** Write `rtGI.rgen` and add it to `SHADER_SRC`. Build: glslc compiles it with no errors.
- [ ] **Step 2:** Make the pipeline creation (misses `{ rtShadow.rmiss, rtShadowOcclusion.rmiss }`, hit `rtShadow.rchit`, push `sizeof(RtGiPush)`), the toggles and the gating. Temporarily default `rtGiEnabled_ = true` and `groundPlaneEnabled_ = true` for the check, then revert.
- [ ] **Step 3: Verify.** RT Debug on with GI forced on:
  - the GI buffer shows grainy, noisy irradiance;
  - the plane's region near the grid is darker (the grid occludes sky);
  - the monkeys' undersides take on a red-clay tint;
  - sky-facing tops are close to the sky color.
  Then test all four shadow/GI on-off combinations: 0 validation lines each. RT timestamp: write down the value at 1 and at 4 rays per pixel.
- [ ] **Step 4: Commit** (ask first) `feat(rt): one-bounce diffuse GI pipeline (rtGI.rgen)`.

### Task 5: Raster integration, SceneData flag, UI

**Files:**
- Modify: `shaders/common/pbr.glsl`, `shaders/triangle.frag`, `shaders/triangle_refractive.frag`
- Modify: `include/vulkan/lighting/SceneData.h` (comment for `lightDirection.w`)
- Modify: `src/vulkan/frame/FrameRenderer.cpp` (`scene.lightDirection.w`; "Lighting" window)

**Interfaces:**
- Consumes: Task 3 `rtGiImage` GLSL binding, Task 4 `rtGiActive()`, `rtGiFallbackDebug()`, `rtGiRaysPerPixel()`.
- Produces, in `pbr.glsl`:
  - `bool rtDistanceAgrees(float rtDist, vec3 worldPos)`: the existing test (`rtDist > 0 && abs(rtDist - d) <= 0.02*d + 0.05`), now also called by `sceneShadow()` with identical math. The shadow results must not change.
  - `bool rtGiFellBack = false;` and `vec3 sceneIrradiance(vec3 N, vec3 worldPos)`. It returns `texture(irradianceMap, N).rgb` when `scene.lightDirection.w < 0.5` or when the distance check fails (setting `rtGiFellBack`), otherwise `texelFetch(rtGiImage, ivec2(gl_FragCoord.xy), 0).rgb`.
  - `vec3 applyRtGiDebug(vec3 color)`: when `lightDirection.w > 1.5 && rtGiFellBack`, returns `mix(color, vec3(0,1,1), 0.6)`.
  - Both fragment shaders: replace the `texture(irradianceMap, N)` line with `sceneIrradiance(N, fragWorldPos)`, and call `applyRtGiDebug` right after `applyRtShadowDebug`.

- [ ] **Step 1:** Make the shader changes. In GeometryPass, set `scene.lightDirection.w = !rtGiActive() ? 0 : (rtGiFallbackDebug() ? 2 : 1)`.
- [ ] **Step 2:** "Lighting" window, after the Shadows block, following the same disabled-when-unavailable pattern and messages:
  - `Combo("Indirect diffuse", {"IBL irradiance", "Ray traced (1 bounce)"})`;
  - while GI is active: `SliderInt("GI rays/pixel", 1..16)` and `Checkbox("Show GI fallback (cyan)")`.
- [ ] **Step 3: Verify** (screenshots of each into the scratchpad):
  - Defaults pixel A/B: exit 0. Also "Shadows: Ray traced" alone versus the pre-change build with the same setting: exit 0, which proves the `rtDistanceAgrees` refactor changed nothing.
  - Plane on + GI on: red-clay tint on the monkeys' undersides and the lower layers, and darker contact regions on the plane under the grid, compared with GI off. The image is noisy (expected until Phase 27). More rays per pixel reduces the noise.
  - Fallback cyan: only thin silhouette rims at LOD0. Force LOD2 with the threshold sliders: more rim pixels are cyan, but there is no wrong-surface GI inside the silhouettes.
  - Review Focus 4: fire into the grid (plane + GI on); no black or NaN patches.
  - Review Focus 5: set Direction.y > 0; no NaNs.
  - `-DisableRt`: the GI combo is greyed out; 0 lines.
- [ ] **Step 4: Commit** (ask first) `feat(rt): raster ambient uses RT GI where RT/raster agree`.

### Task 6: Docs + verify tooling

**Files:**
- Modify: `docs/roadmap.md` (Phase 26 entry in the style of Phase 25's: status, bullets, measured RT ms, limitations; "Next direction" status line → Phases 24-26 complete)
- Modify: `docs/TECHNICAL_NOTES.md` (new §50: design, irradiance-convention derivation, slot table, ground-plane decisions, limitations)
- Modify: `docs/architecture.md` (RT pass now runs up to two pipelines; GroundPlane module; IBL set bindings 3/4)
- Modify: `docs/superpowers/specs/2026-12-04-ray-tracing-gi-design.md` (Status line: Phase 26 implemented)
- Modify: `tools/verify/README.md` (re-measure the coordinate table; the Lighting window grew)

Limitations to record (all known, none a bug):
- 1–16 spp with no denoising (Phase 27).
- Bounce albedo ignores textures (grid = white even with textures on).
- The plane is receive-only in the shadow map but occludes in RT.
- Instances can be blasted through the plane (no collision).
- The plane is not counted in the GPU culling stats.

- [ ] **Step 1:** Write the doc updates.
- [ ] **Step 2: Verify.** Every coordinate in the README table, re-measured on a fresh 1296×759 screenshot, clicks the named control (one `run-app.ps1` run that clicks each one and screenshots).
- [ ] **Step 3: Commit** (ask first) `docs: Phase 26 one-bounce RT GI`.
