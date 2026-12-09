# Setup Guide

Detailed setup and build instructions for Vulkan GPU Pipeline.

---

## 1. System requirements

| Requirement | Minimum |
|---|---|
| OS | Windows 10 / 11 |
| CMake | 3.20 |
| Compiler | MSVC 2022 or newer (recommended; last tested with MSVC 19.52) or MinGW-w64 (untested) |
| GPU | Vulkan 1.3 capable (`VulkanInstance` requests `VK_API_VERSION_1_3`). Ray tracing (Phase 24-26) additionally needs `VK_KHR_ray_tracing_pipeline` + `VK_KHR_acceleration_structure`; without them the app falls back to the non-RT path |

---

## 2. Vulkan SDK

Download: https://vulkan.lunarg.com/sdk/home
Tested version: `1.4.350.0`

During installation, select:
- GLM headers
- Debug shader toolchain libraries (`glslc` is required for shader compilation)
- VMA header

After install, verify the environment:

```bash
vulkaninfo
glslc --version
```

If `vulkaninfo` fails, the `VULKAN_SDK` environment variable is likely not set.
Re-run the Vulkan SDK installer and ensure "Add to PATH" is checked.

---

## 3. Clone the repository

```bash
git clone --recursive https://github.com/Gavin-Dementia/vulkan-gpu-pipeline.git
cd vulkan-gpu-pipeline
```

If already cloned without `--recursive`:

```bash
git submodule update --init --recursive
```

This pulls GLFW and GLM into `third_party/`.

---

## 4. Build

```bash
cmake -S . -B build
cmake --build build
```

What happens during build:
- GLFW is compiled from source (submodule)
- Shaders in `shaders/` are compiled to SPIR-V via `glslc` and placed in `build/bin/shaders/compiled/`
- Assets in `assets/` are copied to `build/bin/assets/`
- Executable is placed at `build/bin/app.exe` (MSVC's multi-config generator
  actually places it at `build/bin/Debug/app.exe`; a Visual Studio + CMake-presets
  workflow may instead output to `out/build/<preset>/bin/app.exe`)

To rebuild shaders after editing `.vert` or `.frag` files, re-run `cmake --build build`.

**Verifying a change.** There is no automated test suite.
`tools/verify/run-app.ps1` launches the app, drives it with a scripted
step list (resize, clicks, ImGui toggles), takes screenshots and fails on
any validation-layer line. `tools/verify/diff-shots.py` pixel-compares
two screenshots. Use `-StartPaused` (`RENDERER_START_PAUSED=1`) for
deterministic before/after frames. For the CPU scene simulation
(projectile, blast, collision), which screenshots can't pin down,
`RENDERER_SIM_SELFTEST=1` runs a fixed scripted sequence and prints a
checksum that must match before and after a refactor. See
`tools/verify/README.md`.

---

## 5. Project structure

```
vulkan-gpu-pipeline/
├── assets/                    OBJ meshes, textures
├── docs/                      project docs - start at docs/README.md (index)
├── include/
│   ├── app/                   Application (main loop; owns VulkanContext + FrameRenderer)
│   ├── core/                  Camera, Projectile, SceneSimulation (no Vulkan)
│   ├── ui/                    ImGuiLayer (ImGui backend), DebugPanels (debug windows)
│   └── vulkan/
│       ├── buffer/            VulkanBuffer, VertexBuffer, IndexBuffer,
│       │                      UniformBuffer, IndirectDrawBuffer
│       ├── command/           VulkanCommandPool
│       ├── context/           ShadowResources, IblResources, CullingResources,
│       │                      RayTracingResources (resource groups owned
│       │                      by VulkanContext)
│       ├── core/              VulkanInstance
│       ├── culling/           Frustum (Gribb-Hartmann plane extraction)
│       ├── descriptor/        VulkanDescriptor, ComputeDescriptor,
│       │                      CubeSamplerDescriptor, IBLDescriptor
│       ├── device/            VulkanDevice, RayTracingFunctions (KHR RT entry
│       │                      points, loaded at device creation)
│       ├── VulkanContext.h    owns the core Vulkan objects, scene targets and
│       │                      the context/ sub-objects
│       ├── RenderSettings.h   UI-tunable render settings (owned by VulkanContext)
│       ├── frame/             FrameContext, FrameRenderer, FrameGraph, FrameStats
│       ├── instance/          InstanceData (per-instance vertex attribute)
│       ├── lighting/          SceneData.h (SceneData UBO, MaterialPushConstants)
│       ├── particles/         empty placeholder (.gitkeep) for a future particle
│       │                      pipeline; nothing planned in docs/planning/roadmap.md yet
│       ├── pipeline/          VulkanPipeline, VulkanComputePipeline, VulkanShadowPipeline,
│       │                      VulkanEnvCapturePipeline, VulkanSkyboxPipeline,
│       │                      VulkanIrradiancePipeline, VulkanPrefilterPipeline,
│       │                      VulkanBRDFLutPipeline
│       ├── platform/          VulkanSurface
│       ├── raytracing/        VulkanAccelerationStructure (BLAS/TLAS), VulkanRtImage,
│       │                      RayTracingDescriptor, VulkanRayTracingPipeline
│       ├── renderpass/        VulkanRenderPass, VulkanFramebuffer, VulkanDepthBuffer,
│       │                      VulkanShadowMap, VulkanSceneColorTarget
│       ├── resource/          ShaderLoader, ObjLoader, GroundPlane
│       ├── swapchain/         VulkanSwapchain
│       └── texture/           VulkanTexture, Material, VulkanCubemap, VulkanBRDFLut
├── shaders/                   GLSL source (triangle.vert/frag, culling.comp,
│                              cullingCoarse.comp, shadow.vert, fullscreenTriangle.vert,
│                              envCapture.frag, skybox.frag, irradianceConvolve.frag,
│                              prefilterEnv.frag, brdfLUT.frag, sortInstances.comp, 
│                              triangle_refractive.frag, rtDebug.rgen/rmiss/rchit,
│                              rtShadow.rgen/rmiss/rchit, rtShadowOcclusion.rmiss,
│                              rtGI.rgen; shared PBR code in common/pbr.glsl)
├── src/                       Implementation (.cpp), mirrors include/
├── tools/verify/              run-app.ps1 (scripted run + screenshots + validation
│                              check), diff-shots.py (pixel diff) - see its README
├── tools/docs/                check_doc_refs.py (docs vs. code drift check, see
│                              docs/guides/dev-workflow.md §1)
└── third_party/               GLFW, GLM, ImGui, stb, tinyobjloader
```

---

## 6. CMake design notes

- GLFW: compiled as submodule, no system install needed
- GLM: header-only interface library
- tinyobjloader: header-only interface library (`third_party/tinyobjloader/`)
- Vulkan: located via `find_package(Vulkan REQUIRED)` — requires Vulkan SDK on PATH
- Shaders: auto-compiled via `add_custom_command` using `glslc`
- Assets: auto-copied via `POST_BUILD` step

No external package manager (vcpkg, conan) required.

---

## 7. Common issues

**`find_package(Vulkan)` fails**
- Ensure Vulkan SDK is installed and `VULKAN_SDK` is in environment variables
- Re-open terminal after SDK install

**`glslc` not found**
- Ensure Vulkan SDK installed the shader toolchain component
- Check: `where glslc` on Windows

**Submodule directory empty**
- Run: `git submodule update --init --recursive`

**`WinMain` linker error**
- `add_executable(app ...)` has no `WIN32` flag, so the app builds as a console-subsystem program with a plain `main()`; don't add `WIN32` (it would need a `WinMain`)

**Assets not found at runtime / crashes with `[Texture] stbi error: can't fopen` then `abort()`**
- The POST_BUILD step copies `assets/`/`shaders/compiled/` to `build/bin/assets/`
  and `build/bin/shaders/`, **not** `build/bin/Debug/` — but the executable
  itself is at `build/bin/Debug/app.exe` (see §4). Launch it with `build/bin`
  as the working directory, not from inside the `Debug/` subfolder, or the
  relative asset/shader paths won't resolve (see the bugs table in
  `docs/decisions/bugs.md` for what this looks like when it goes uncaught).
- If assets are still missing after that, manually copy or re-run `cmake --build build`

---

## 8. FrameGraph design note

Passes are registered with explicit dependency lists and a `PassStage`
(`Compute`, `RayTracing`, `Shadow`, `Graphics`, or `UI` — see `FrameGraph.h`):

```cpp
int cullingPass  = graph->addPass({ "GPUCullingPass", {}, ..., PassStage::Compute });
graph->addPass({ "RayTracingPass", {}, ..., PassStage::RayTracing });
int shadowPass   = graph->addPass({ "ShadowPass", {}, ..., PassStage::Shadow });
int geometryPass = graph->addPass({ "GeometryPass", { cullingPass, shadowPass }, ..., PassStage::Graphics });
int uiPass       = graph->addPass({ "ImGuiPass", { geometryPass }, ..., PassStage::UI });
graph->build();  // resolves topological order, detects cycles
```

`build()` uses Kahn's algorithm to sort passes. A cycle throws
`std::runtime_error("FrameGraph has cycle!")` before the first frame.

Each stage has its own explicit wrapper in `FrameRenderer::drawFrame()`:
`executeCompute()` runs outside any render pass, `executeRayTracing()`
(Phase 24) also runs outside any render pass, wrapped by
`recordRayTracingPass()` (which owns the TLAS build, barriers and
gating), `executeShadow()` runs
inside the shadow map's own depth-only render pass, `executeGraphics()`
runs inside the offscreen scene render pass, and `executeUI()` runs inside
the swapchain's own render pass — see `docs/TECHNICAL_NOTES.md` §22 for
why a third render pass needed a third `PassStage` rather than reusing
`Graphics`, §24 for why the dockable-viewport work needed a 4th
(`UI`) the same way, and §48 for the 5th (`RayTracing`), which needs no
render pass at all but has its own barriers and on/off gating. A new pass within an existing stage can be inserted
by adding a node with the appropriate dependencies; a genuinely new stage
(its own render pass/framebuffer) needs a new `PassStage` enum value plus
a matching `execute*()` method and wrapper in `drawFrame()`, following
the `Shadow` stage as the template — as `UI` itself did.

