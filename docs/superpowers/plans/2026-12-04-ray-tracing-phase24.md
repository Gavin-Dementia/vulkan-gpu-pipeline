# Ray-Traced GI — Roadmap Update + Phase 24 (RT Infrastructure) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Record the ray-traced GI direction in the roadmap, then build Phase 24: RT-capable device selection, acceleration structures that track the live scene, and a full RT pipeline + SBT whose output is visible in an "RT Debug" ImGui window.

**Architecture:** A new `PassStage::RayTracing` runs between `Compute` and `Shadow`. Each frame it rebuilds a TLAS from the same CPU simulation data that feeds `objectBuffer_`, then `vkCmdTraceRaysKHR` writes an instance-ID debug image that ImGui displays. Everything RT-related is skipped when the GPU lacks RT or the toggle is off, so the raster path is unchanged by default.

**Tech Stack:** C++17, Vulkan 1.3 + `VK_KHR_acceleration_structure` / `VK_KHR_ray_tracing_pipeline` / `VK_KHR_deferred_host_operations`, GLSL `GL_EXT_ray_tracing` via `glslc`, GLM, ImGui (docking).

**Spec:** `docs/superpowers/specs/2026-12-04-ray-tracing-gi-design.md`

**Scope note:** The spec covers Phases 24–27. Only Phase 24 is planned here. Phases 25 (RT shadows), 26 (one-bounce GI), and 27 (denoise) each get their own plan once the phase before them has landed, since each one builds on interfaces this plan creates.

## Global Constraints

- No test suite and no lint exist. "Test" in this repo means: builds cleanly, runs with **zero validation-layer errors** in the console, and looks/behaves correctly. Every verification step below is one of those three.
- **Every `git commit` needs the user's explicit approval, asked separately each time.** Earlier approvals do not carry over. Never push without approval, and before any push check every `.md` for accuracy.
- `CMakeLists.txt` uses explicit source lists. Every new `.cpp` goes into a `set(...)` list, and every new shader goes into `SHADER_SRC`.
- Every `HOST_VISIBLE` buffer must also be `HOST_COHERENT` and persistently mapped through `VulkanBuffer`.
- With every RT toggle off (the default), rendering must match pre-Phase-24 behavior.
- On a GPU without RT support, the app must run with all RT features disabled and must not crash.
- RT ignores transparency and refraction; every instance is traced as opaque.
- The TLAS uses LOD0's BLAS for every grid instance (spec, "Calls made by Claude"). The projectile uses LOD2's BLAS.
- Keep `docs/architecture.md`, `docs/TECHNICAL_NOTES.md`, and `docs/roadmap.md` in sync with the code (CLAUDE.md).

## Review Focus

1. **No-RT fallback:** with `RENDERER_DISABLE_RT=1` set (simulating the AMD iGPU or any non-RT GPU), the app starts, logs `ray tracing: off`, hides or disables the RT toggle, and renders exactly as before. Covered in Task 2 and Task 5.
2. **Resize while RT Debug is on:** dragging the Viewport panel or the OS window border recreates the RT output image and re-registers its ImGui texture, with no validation errors and no stale image. Covered in Task 5.
3. **Instance count changes every frame:** firing a projectile and letting it expire switches the TLAS between 343 and 344 instances. The TLAS is sized for `OBJECT_COUNT + 1` and builds with the live count. Covered in Task 3 and Task 5.
4. **Transform layout:** `VkTransformMatrixKHR` is 3×4 **row-major**; GLM is column-major. A transposed upload shows up as RT colors drifting away from the raster silhouettes as the grid spins. Verify with spin running, spin paused (T), and after a blast (R to reset). Covered in Task 3 and Task 5.
5. **Frames in flight:** the CPU writes frame N+1's TLAS instance data while the GPU may still trace frame N. Instance buffer, scratch buffer, and TLAS are therefore one per frame-in-flight slot. Covered in Task 3.

---

### Task 1: Roadmap — record the RT GI direction

**Files:**
- Modify: `docs/roadmap.md` (the `## Open / not yet started` section starting at line 1102, and `## Long-term goals` at line 1171)

- [ ] **Step 1: Add a `### Next direction — ray-traced global illumination` subsection** under `## Open / not yet started`, before `### Refactor backlog`. One short paragraph on why (indirect light today is baked-once sky-only IBL, with no inter-object bounce and no re-bake on a light change), then a list of planned phases, each marked **Planned**:
  - Phase 24 — RT infrastructure + RT Debug view
  - Phase 25 — RT shadows (A/B against the shadow map)
  - Phase 26 — one-bounce diffuse GI replacing the irradiance diffuse term (ground plane / walls added for visible bounce)
  - Phase 27 — denoising (temporal accumulation + à-trous)
  - Later extensions: multi-bounce, RT reflections, path-traced reference mode, per-material hit groups

  Link the spec path. Mention that approach B (full RT pipeline + SBT) was chosen over inline ray queries, and why.
- [ ] **Step 2: Update `## Long-term goals`:** add a bullet for ray-traced GI as the active direction, pointing at the subsection from Step 1. Leave the particle scaffold unmentioned (user decision).
- [ ] **Step 3: Verify:** reread both edits against the spec; every phase name and number matches the spec exactly.
- [ ] **Step 4: Ask the user to approve the commit**, then:

```bash
git add docs/roadmap.md docs/superpowers/specs/2026-12-04-ray-tracing-gi-design.md docs/superpowers/plans/2026-12-04-ray-tracing-phase24.md
git commit -m "docs: plan ray-traced GI direction (Phases 24-27)"
```

---

### Task 2: RT-capable device selection, features, and function loading

**Files:**
- Modify: `include/vulkan/device/VulkanDevice.h`, `src/vulkan/device/VulkanDevice.cpp`
- Create: `include/vulkan/raytracing/RayTracingFunctions.h`, `src/vulkan/raytracing/RayTracingFunctions.cpp`
- Modify: `CMakeLists.txt` (new `set(VULKAN_RAYTRACING_SRC ...)` list, added to `add_executable`)

**Interfaces:**
- Produces:
  - `bool VulkanDevice::rayTracingSupported() const`
  - `const VkPhysicalDeviceRayTracingPipelinePropertiesKHR& VulkanDevice::rtPipelineProperties() const` (handle size/alignment for the SBT)
  - `const VkPhysicalDeviceAccelerationStructurePropertiesKHR& VulkanDevice::asProperties() const` (`minAccelerationStructureScratchOffsetAlignment`)
  - `const RayTracingFunctions& VulkanDevice::rt() const`
  - `struct RayTracingFunctions { PFN_vkCreateAccelerationStructureKHR createAccelerationStructure; PFN_vkDestroyAccelerationStructureKHR destroyAccelerationStructure; PFN_vkGetAccelerationStructureBuildSizesKHR getBuildSizes; PFN_vkCmdBuildAccelerationStructuresKHR cmdBuild; PFN_vkGetAccelerationStructureDeviceAddressKHR getAddress; PFN_vkCreateRayTracingPipelinesKHR createPipelines; PFN_vkGetRayTracingShaderGroupHandlesKHR getGroupHandles; PFN_vkCmdTraceRaysKHR cmdTraceRays; void load(VkDevice); };`

- [ ] **Step 1: Device scoring in `pickPhysicalDevice()`:** a device must pass `isDeviceSuitable()` (unchanged: swapchain + queues). Score = `1000` if `VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU`, plus `500` if it supports all three RT extensions and the `accelerationStructure`, `rayTracingPipeline`, and `bufferDeviceAddress` features. Highest score wins. If the environment variable `RENDERER_DISABLE_RT` is set to `1`, treat every device as not RT-capable (Review Focus 1).
- [ ] **Step 2: `createLogicalDevice()`:** when RT is supported, append the three extension names and chain `VkPhysicalDeviceVulkan12Features{bufferDeviceAddress}` → `VkPhysicalDeviceAccelerationStructureFeaturesKHR` → `VkPhysicalDeviceRayTracingPipelineFeaturesKHR` through `VkPhysicalDeviceFeatures2` in `pNext` (replacing `pEnabledFeatures`, which is all-false today anyway). When RT is not supported, the extension list and features stay exactly as they are today.
- [ ] **Step 3: Query RT properties and load function pointers** (via `vkGetDeviceProcAddr`) right after device creation, only when RT is supported. Log one line: `[VulkanDevice] Using <deviceName> (ray tracing: on|off)`.
- [ ] **Step 4: Build.** Run: `cmake --build build --config Debug`. Expected: builds with no new warnings.
- [ ] **Step 5: Run normally.** Expected: the log names `NVIDIA GeForce RTX 5070 Ti (ray tracing: on)`, no validation errors, and the scene renders as before.
- [ ] **Step 6: Run with `RENDERER_DISABLE_RT=1`.** Expected: `ray tracing: off`, no validation errors, and the scene renders identically.
- [ ] **Step 7: Ask the user to approve the commit**, then commit with `feat(rt): prefer RT-capable GPU, enable RT extensions/features`.

---

### Task 3: Buffer device addresses + acceleration structures

**Files:**
- Modify: `include/vulkan/buffer/VulkanBuffer.h`, `src/vulkan/buffer/VulkanBuffer.cpp`
- Modify: `include/vulkan/buffer/VertexBuffer.h`, `src/vulkan/buffer/VertexBuffer.cpp`, `include/vulkan/buffer/IndexBuffer.h`, `src/vulkan/buffer/IndexBuffer.cpp`
- Create: `include/vulkan/raytracing/VulkanAccelerationStructure.h`, `src/vulkan/raytracing/VulkanAccelerationStructure.cpp`
- Modify: `include/vulkan/VulkanContext.h`, `src/vulkan/VulkanContext.cpp` (`initSceneData()`, destroy path, new instance builder)
- Modify: `CMakeLists.txt` (`VULKAN_RAYTRACING_SRC`)

**Interfaces:**
- Consumes: `VulkanDevice::rayTracingSupported()`, `rt()`, `asProperties()` (Task 2)
- Produces:
  - `VkDeviceAddress VulkanBuffer::deviceAddress(VkDevice device) const`. `create()` chains `VkMemoryAllocateFlagsInfo{VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT}` automatically whenever `usage` contains `VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT`. No signature change.
  - `VertexBuffer::create(..., const std::vector<Vertex>&, VkBufferUsageFlags extraUsage = 0)` and the same trailing parameter on `IndexBuffer::create`. Both also gain `VkDeviceAddress deviceAddress(VkDevice) const`.
  - `class VulkanBlas { void build(const VulkanDevice&, VkCommandPool, VkQueue, VkDeviceAddress vertexAddr, uint32_t vertexCount, VkDeviceAddress indexAddr, uint32_t indexCount); VkDeviceAddress address() const; void destroy(const VulkanDevice&); };` Vertex format is `R32G32B32_SFLOAT`, stride `sizeof(Vertex)`, `OPAQUE` geometry, `PREFER_FAST_TRACE`, built once with a one-shot command buffer.
  - `class VulkanTlas { void create(const VulkanDevice&, uint32_t maxInstances); void recordBuild(VkCommandBuffer, uint32_t frameSlot, const std::vector<VkAccelerationStructureInstanceKHR>&); VkAccelerationStructureKHR handle(uint32_t frameSlot) const; void destroy(const VulkanDevice&); };` Per frame slot (2 slots): one TLAS, one `HOST_VISIBLE|HOST_COHERENT` instance buffer, and one scratch buffer aligned to `minAccelerationStructureScratchOffsetAlignment`. Full rebuild every frame with `PREFER_FAST_BUILD`.
  - `std::vector<VkAccelerationStructureInstanceKHR> VulkanContext::buildRtInstances() const`
  - `VulkanTlas& VulkanContext::tlas()`, `bool VulkanContext::rtReady() const` (RT supported and AS built)

- [ ] **Step 1: `VulkanBuffer` device address support** as specified above.
- [ ] **Step 2: Vertex/index `extraUsage`.** In `initSceneData()`, pass `SHADER_DEVICE_ADDRESS_BIT | ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | STORAGE_BUFFER_BIT` only when `rayTracingSupported()`, otherwise `0`. `STORAGE_BUFFER_BIT` is there for Phase 26's vertex fetch.
- [ ] **Step 3: Build, then run in both modes** (normal and `RENDERER_DISABLE_RT=1`). Expected: no validation errors and identical rendering. This proves the usage flags are harmless before any AS exists.
- [ ] **Step 4: Implement `VulkanBlas` and build one BLAS per `lods_[i]`** at the end of `initSceneData()` when RT is supported. Log `[RT] BLAS built: 968 / 289 / 47 triangles` (the counts must match Phase 18's numbers).
- [ ] **Step 5: Implement `VulkanTlas` and `buildRtInstances()`.**
  - Grid instances: one per instance, `i` in `[0, OBJECT_COUNT)`. Transform = Y-rotation by `spinAngle()` with translation `instanceCurrentPositions_[i]`, which matches `triangle.vert`'s `ubo.model * pos + instancePos`. `instanceCustomIndex = i`, `mask = 0xFF`, `sbtRecordOffset = 0`, `flags = TRIANGLE_FACING_CULL_DISABLE`, reference = LOD0 BLAS address.
  - Projectile (only while active): identity rotation, translation = projectile position, `instanceCustomIndex = OBJECT_COUNT`, reference = LOD2 BLAS address.
  - Write the 3×4 row-major transform explicitly: `t.matrix[row][col] = m[col][row]` for `row < 3` from the GLM `mat4` (Review Focus 4).
  - Create the TLAS with `maxInstances = OBJECT_COUNT + 1` (Review Focus 3).
- [ ] **Step 6: Build and run.** Expected: the BLAS log line appears, there are no validation errors, and shutdown is clean (no "objects not destroyed" validation messages). The TLAS is not built per frame yet; Task 4 records it.
- [ ] **Step 7: Ask the user to approve the commit**, then commit with `feat(rt): buffer device addresses, per-LOD BLAS, per-frame TLAS`.

---

### Task 4: RT pipeline, SBT, and the RayTracing pass stage

**Files:**
- Create: `include/vulkan/raytracing/VulkanRayTracingPipeline.h`, `src/vulkan/raytracing/VulkanRayTracingPipeline.cpp`
- Create: `include/vulkan/raytracing/RayTracingDescriptor.h`, `src/vulkan/raytracing/RayTracingDescriptor.cpp`
- Create: `include/vulkan/raytracing/VulkanRtImage.h`, `src/vulkan/raytracing/VulkanRtImage.cpp`
- Create: `shaders/rtDebug.rgen`, `shaders/rtDebug.rmiss`, `shaders/rtDebug.rchit`
- Modify: `include/vulkan/frame/FrameGraph.h`, `src/vulkan/frame/FrameGraph.cpp`
- Modify: `src/vulkan/frame/FrameRenderer.cpp` (+ its header): new `recordRayTracingPass()`, timestamp markers
- Modify: `include/vulkan/VulkanContext.h`, `src/vulkan/VulkanContext.cpp`
- Modify: `CMakeLists.txt` (`SHADER_SRC`, the shader compile rule, `VULKAN_RAYTRACING_SRC`)

**Interfaces:**
- Consumes: `VulkanTlas::recordBuild/handle`, `VulkanContext::buildRtInstances()`, `rtReady()` (Task 3); `VulkanDevice::rt()`, `rtPipelineProperties()` (Task 2)
- Produces:
  - `PassStage::RayTracing` and `void FrameGraph::executeRayTracing(VkCommandBuffer)`
  - `class VulkanRtImage { void create(const VulkanDevice&, uint32_t w, uint32_t h); void destroy(VkDevice); VkImage image() const; VkImageView view() const; VkSampler sampler() const; VkExtent2D extent() const; };` Format `R16G16B16A16_SFLOAT` (Phase 26 will write HDR irradiance into the same class), usage `STORAGE | SAMPLED`.
  - `RayTracingDescriptor`: set 0. Binding 0 = TLAS (`ACCELERATION_STRUCTURE_KHR`), binding 1 = storage image (the RT output). One set per frame slot, since the TLAS is per slot. `void update(VkDevice, uint32_t slot, VkAccelerationStructureKHR, VkImageView)`.
  - `class VulkanRayTracingPipeline { void create(const VulkanDevice&, VkDescriptorSetLayout, const char* rgen, const char* rmiss, const char* rchit); void traceRays(VkCommandBuffer, uint32_t w, uint32_t h) const; void destroy(const VulkanDevice&); };` Owns the SBT: 3 groups (raygen / miss / hit), each region aligned to `shaderGroupBaseAlignment`, handle stride aligned to `shaderGroupHandleAlignment`, in one `HOST_VISIBLE|HOST_COHERENT` buffer with `SHADER_BINDING_TABLE_BIT_KHR | SHADER_DEVICE_ADDRESS_BIT`.
  - Push constant `RtCameraPush { glm::mat4 invView; glm::mat4 invProj; }` (128 bytes, the guaranteed minimum), stage `RAYGEN`.
  - `bool VulkanContext::rtDebugEnabled() const` / `void setRtDebugEnabled(bool)`, default `false`.

- [ ] **Step 1: Shader compile rule.** In `CMakeLists.txt`'s `foreach(SHADER ...)`, add `--target-env=vulkan1.3` **only** for `.rgen`/`.rmiss`/`.rchit` (an `if` on the file extension), so existing shaders compile byte-identically. Add the 3 files to `SHADER_SRC`.
- [ ] **Step 2: Debug shaders.**
  - `rtDebug.rgen`: build a camera ray per pixel from `invView`/`invProj` (NDC → view → world), then `traceRayEXT` (tMin `0.001`, tMax `1000.0`) and `imageStore` the payload.
  - `rtDebug.rchit`: payload = a stable per-instance color hashed from `gl_InstanceCustomIndexEXT`; the projectile (`== 343`) is pure white.
  - `rtDebug.rmiss`: payload = `vec3(0.05)`.
- [ ] **Step 3: Implement `VulkanRtImage`, `RayTracingDescriptor`, and `VulkanRayTracingPipeline`** as specified. Create all of them in `VulkanContext` only when `rayTracingSupported()`. The RT image matches `sceneColorTarget_`'s extent.
- [ ] **Step 4: Pass stage + recording.** Add `PassStage::RayTracing` and `executeRayTracing()` following the Shadow-stage template (`docs/setup.md` §8). In `FrameRenderer`, add `recordRayTracingPass()` between `recordComputePass()` and `recordShadowPass()`. It does nothing unless `rtReady() && rtDebugEnabled()`. Order inside it:
  1. `tlas().recordBuild(cmd, slot, buildRtInstances())`
  2. barrier: `ACCELERATION_STRUCTURE_BUILD` / `AS_WRITE` → `RAY_TRACING_SHADER` / `AS_READ`
  3. RT image transition → `GENERAL`
  4. bind pipeline + descriptor set for `slot`, push `RtCameraPush` (using the same `aspectRatio` the scene pass uses this frame)
  5. `traceRays(w, h)`
  6. transition → `SHADER_READ_ONLY_OPTIMAL` for ImGui sampling
- [ ] **Step 5: Timestamps.** Add one marker after the RayTracing stage and a "Ray Tracing" row in "GPU Culling Stats". The Shadow interval must not silently absorb RT time. Follow Phase 10's existing per-slot query-pool pattern; grow the query count from 4 to 5.
- [ ] **Step 6: Build.** Expected: the 3 `.spv` files are produced and the build has no warnings.
- [ ] **Step 7: Run with `rtDebugEnabled_` temporarily forced `true` in code.** Expected: no validation errors and a nonzero "Ray Tracing" timestamp. Revert the forced value before committing.
- [ ] **Step 8: Run with `RENDERER_DISABLE_RT=1`.** Expected: no RT objects created, the "Ray Tracing" row shows `N/A`, no validation errors.
- [ ] **Step 9: Ask the user to approve the commit**, then commit with `feat(rt): ray tracing pipeline, SBT, and RayTracing pass stage`.

---

### Task 5: "RT Debug" window, resize handling, visual verification, docs

**Files:**
- Modify: `src/vulkan/frame/FrameRenderer.cpp` (ImGui window + dock layout + texture registration)
- Modify: `src/vulkan/VulkanContext.cpp` (`resizeSceneTarget()`)
- Modify: `docs/architecture.md`, `docs/TECHNICAL_NOTES.md` (new section, next free § number), `docs/roadmap.md` (Phase 24 → Complete), `README.md` (feature list / controls, if the RT toggle belongs there)

**Interfaces:**
- Consumes: `VulkanRtImage`, `rtDebugEnabled()/setRtDebugEnabled()` (Task 4)

- [ ] **Step 1: "RT Debug" ImGui window**, docked in the same right-hand tab group as "Shadow Map" (`DockBuilderDockWindow`). Contents: an "Enable RT Debug View" checkbox; the RT image via `ImGui_ImplVulkan_AddTexture` at the Viewport's aspect ratio; the instance count of the last TLAS build. When RT is unsupported, show `Ray tracing not supported on <deviceName>` and no checkbox.
- [ ] **Step 2: Resize** (Review Focus 2). In `resizeSceneTarget()`, destroy and recreate the RT image at the new extent, rewrite binding 1 in both slots' descriptor sets, and re-register the ImGui texture (same remove/add pattern as `sceneViewportSet_`).
- [ ] **Step 3: Build and run.** Verify each of these by eye, with no validation errors throughout:
  - RT Debug off (default): identical to before Phase 24, and the "Ray Tracing" timing is ~0.
  - RT Debug on: each monkey gets a flat color; silhouettes line up with the Viewport at LOD0 distance (small differences at LOD1/LOD2 distances are expected per the spec).
  - Spin running, then paused with **T**: colors stay locked to the monkeys (Review Focus 4).
  - Fire a projectile: a white monkey appears and travels; after impact the scattered instances line up; **R** resets and they still line up (Review Focus 3).
  - Drag the Viewport panel border and the OS window border; minimize and restore: the RT image follows with no errors (Review Focus 2).
  - Relaunch with `RENDERER_DISABLE_RT=1`: the window shows the "not supported" text (Review Focus 1).
- [ ] **Step 4: Docs.**
  - `architecture.md`: an RT section (module responsibilities, frame order including the new stage, dependency graph).
  - `TECHNICAL_NOTES.md`: the device-scoring rationale (dual GPU), LOD0-only BLAS and its silhouette trade-off, the row-major transform trap, per-slot TLAS/scratch/instance buffers, the `--target-env` scoping, and any real bug hit during the work.
  - `roadmap.md`: Phase 24 → **Complete**, in the same style as earlier phases.
- [ ] **Step 5: Ask the user to approve the commit**, then commit with `feat(rt): RT Debug view; docs for Phase 24`.
