# §52. Unused-function and module-dependency check with code_tograph (2026-12-09)

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§51](051-vulkancontext-split.md) · next: [§53](053-rt-gi-denoise.md)

Not a bug fix: a list of findings from code_tograph 0.3.3 (libclang over
`compile_commands.json` of `out/build/x64-Debug`, tree-sitter for the
shaders), run at `4492a26` after the `VulkanContext` split. Unlike the
graphify AST pass in §51, it resolves chained calls
(`context->lod(i).indexBuffer.indexCount()` goes to the index buffer's
`indexCount()`, not to `GroundPlane::indexCount()`) and tells const and
non-const overloads apart, so its "never called" list can be taken
literally. Each of the 19 candidates was grepped over `src/` and
`include/`: none has a call site, so 0 false positives. Each item below
is checked against the source one at a time; the status line records
the result.

**Unused functions (`code-tograph-query unused`).**

| # | Finding | Status |
|---|---|---|
| U1 | `VulkanCommandPool::allocateCommandBuffer` (`VulkanCommandPool.cpp:24`): a full implementation, never called | Dead since it was written (`4851374`, the first frame loop). All 8 command-buffer allocations call `vkAllocateCommandBuffers` directly with `pool.get()` (`FrameRenderer.cpp:1448` for the per-frame buffers, the other 7 are one-shot upload/bake buffers in `IndexBuffer`, `VertexBuffer`, `IblResources`, `VulkanAccelerationStructure`, `VulkanRtImage`, `VulkanTexture` x2). It also ignores the `VkResult`. Safe to delete. |
| U2 | `SceneSimulation::collisionRadius()` / `setCollisionRadius()` (`SceneSimulation.h:36-37`) never called, although the comment at `:19` says `collisionRadius()` is seeded and §51 step 2 lists the collision radius as a simulation setting | Not a missing initialization. `init()` writes `collisionRadius_` directly (`SceneSimulation.cpp:20`) and the hit test reads the member (`:54`); the comment describes the value, not a call. The accessor pair was added as "groundwork" in `0cd7c97` (§21: a hit radius that can diverge from the mesh) and was never connected to the UI. Either add a slider next to Restitution or delete the pair. |
| U3 | Getters with no caller: `GroundPlane::indexCount/vertexCount`, `IblResources::brdfLut/prefilteredCubemap`, `VulkanCubemap::faceSize/mipLevels`, `VulkanBRDFLut::size`, `VulkanBRDFLutPipeline::layout`, `VulkanDevice::getSurface`, `VulkanContext::instance/surface/depthBuffer/material` | Harmless. Each backing member is used inside its own class (e.g. `GroundPlane` draws itself through `record()`, so nobody outside needs its counts); only the outside accessor is unused. Removing them would narrow the interfaces, but changes nothing at runtime. |
| U4 | Const overloads with no caller: `VulkanContext::rt() const`, `scene() const`, `settings() const` (the non-const ones are used) | Unreachable: no `const VulkanContext&` / `*` exists anywhere in `src/` or `include/`. They are the usual const-correct accessor pairs; keep. |

`VertexHash::operator()` / `VertexEqual::operator()` (`ObjLoader.cpp`)
were listed separately as called implicitly (the `unordered_map` in the
OBJ loader); not findings.

**Module dependencies (`code-tograph-query modules`, folders two levels
below `src/` / `include/`).** `VulkanContext.*` is still the hub
(`vulkan/frame` calls it 81 times, `ui` 18), as §51 expected.
`RenderSettings.*` calls nothing (a plain value class), `ui` calls it 42
times. Five pairs of modules call each other:

| # | Cycle (calls one way / back) | Status |
|---|---|---|
| M1 | `vulkan/VulkanContext.*` <-> `core`: 11 / 10 | A folder mix, not a call problem. `core` holds both the top of the program (`Application`, which owns and drives `VulkanContext` and `FrameRenderer`) and Vulkan-free building blocks that `VulkanContext` owns (`SceneSimulation`, `Camera`, `Projectile`). The 11 calls are `VulkanContext` using `scene_`/`camera_`; the 10 back are `Application`. Moving `Application` out of `core` (e.g. to `src/app/`) removes M1 and M2 without changing any code. |
| M2 | `vulkan/frame` <-> `core`: 19 / 3 | Same cause as M1: `FrameRenderer` reads `Camera`/`SceneSimulation` (19); the 3 back are `Application` calling `FrameRenderer`'s init / draw / cleanup. |
| M3 | `ui` <-> `vulkan/VulkanContext.*`: 18 / 2 | `DebugPanels` reads the context (18). The 2 back: `VulkanContext` owns the ImGui backend `imguiLayer_` (`VulkanContext.h:8`, `init` at `VulkanContext.cpp:31`, `destroy` at `:883`). Moving `ImGuiLayer` ownership to `FrameRenderer`, which already owns `DebugPanels`, would break the cycle. Its `init()` takes the window, instance, physical/logical device, graphics queue + family, render pass and swapchain image count, all reachable through existing `VulkanContext` getters (this would give `instance()`, U3, its first caller). It changes when the backend is created and destroyed relative to the other Vulkan objects, so it needs the validation-layer runs of §51 step 3. |
| M4 | `vulkan/raytracing` <-> `vulkan/device`: 25 / 1 | `VulkanDevice` holds the KHR ray-tracing function-pointer table `RayTracingFunctions` and calls `rtFns_.load(device)` (`VulkanDevice.cpp:335`) at device creation; all of `raytracing` then reaches it through `device.rt()`. The table is a device-level extension loader, so moving `RayTracingFunctions.h/.cpp` into `vulkan/device/` removes the cycle (file move + `CMakeLists.txt` list + includes). |
| M5 | `vulkan/resource` <-> `vulkan/raytracing`: 3 / 1 | Benign. `GroundPlane` owns its own BLAS (`GroundPlane.h:11`, 3 calls); the one back is `VulkanRayTracingPipeline` using the generic `ShaderLoader`. Only goes away if `ShaderLoader` moves to a utility folder; not worth it on its own. |

Side finding: `src/graphify-out/cache/` exists (a graphify run with `src/`
as its root). It is covered by `.gitignore:111` and not tracked.

**Outcome (2026-12-09).** One commit per item, in this order:
- U1: `allocateCommandBuffer` deleted.
- M4: `RayTracingFunctions.h/.cpp` moved to `vulkan/device/` (in
  `VULKAN_CORE_SRC` next to `VulkanDevice.cpp`).
- M1 + M2: `Application.h/.cpp` moved to `include/app/` / `src/app/`
  (new `APP_SRC` list). `core/` now holds only `Camera`, `Projectile` and
  `SceneSimulation`, none of which includes Vulkan.
- M3: `FrameRenderer` owns `ImGuiLayer` as `imgui_`. It is created first
  in `FrameRenderer::init()` and destroyed last in
  `FrameRenderer::cleanup()`. `Application` calls those right after
  `VulkanContext::init()` and right before `VulkanContext::cleanup()`, so
  the Vulkan create/destroy order is the same as before.
  `VulkanContext::imguiLayer()` is gone. Verified with `run-app.ps1` with
  RT on and with `-DisableRt`: init, main loop (ImGui pass included) and
  cleanup with 0 validation lines. The scripted steps themselves (resize,
  screenshots) aborted with exit 3 because the machine was in use, so
  there is no pixel A/B for this commit. The ImGui drawing code did not
  change, and the resize path calls the ImGui backend directly, not
  through `ImGuiLayer`.
- U2: accessors deleted. The member and its comment stay, and §21 notes
  the removal. `RENDERER_SIM_SELFTEST` checksum unchanged
  (`0x8965ce179624ce49`, `hit=1`).
- U3, U4, M5: kept, for the reasons in the tables.

Re-running code_tograph afterwards: the only module cycle left is M5,
and the unused list is down from 19 to 15 (U1 and U2 gone;
`VulkanContext::instance()` got its first caller from M3).
