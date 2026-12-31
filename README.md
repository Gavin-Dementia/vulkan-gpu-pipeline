# Vulkan GPU Pipeline

A GPU-driven rendering framework built from scratch in C++17 and Vulkan,
designed around a **FrameGraph DAG** for explicit pass dependency and execution ordering.

Documentation: [`docs/README.md`](docs/README.md) lists every doc and what it
covers (setup, architecture, design decisions, roadmap, development workflow).

---

## Demo

### Texture PBR and GPU Timestamp Performance

![Texture PBR Demo](docs/assets/tex_pbr.gif)

### Image-Based Lighting

![Image-Based Lighting Demo](docs/assets/IBL.gif)

### Mixed Opaque + Transparent Materials

![Mixed Materials Demo](docs/assets/mixed_opaque.gif)

---

## Features

| Feature | Status |
|---|---|
| Vulkan instance / device / swapchain | ✅ |
| RenderPass + Framebuffer | ✅ |
| FrameGraph (DAG, Kahn's algorithm) | ✅ |
| Vertex / Index Buffer | ✅ |
| OBJ mesh loading (tinyobjloader) | ✅ |
| Uniform Buffer (Camera / MVP) | ✅ |
| Texture Sampling | ✅ |
| Depth Buffer | ✅ |
| GPU Frustum Culling (Compute Shader) | ✅ |
| Hierarchical GPU Culling (coarse cluster pass + fine per-object pass) | ✅ |
| GPU LOD Selection (screen-space projected size) | ✅ |
| Multi-LOD Mesh Rendering | ✅ |
| Indirect Draw Buffer | ✅ |
| Mouse-Fired Projectile | ✅ |
| Grid Collision + Scatter (mutual instance collision) | ✅ |
| PBR Lighting (Cook-Torrance BRDF) | ✅ |
| Shadow Mapping (depth-only pass, 3×3 PCF) | ✅ |
| GPU Timestamp Performance Instrumentation | ✅ |
| Dockable Editor UI (ImGui docking, offscreen viewport) | ✅ |
| Live-Resized Viewport Target | ✅ |
| Live-Resized Window / Swapchain | ✅ |
| Texture-based PBR Materials (albedo/normal/metallic-roughness/AO) | ✅ all 3 LODs, toggle default **off** — see below |
| Image-Based Lighting (procedural-sky cubemap, diffuse irradiance, specular prefilter + BRDF LUT) | ✅ |
| Alpha Blending + GPU-Sorted Transparency (odd-even transposition sort) | ✅ |
| Refraction / IOR Shading (glass, jelly — previous-frame scene capture) | ✅ off by default — see below |
| Mixed Opaque + Special-Material Grid Instances (GPU-bucketed) | ✅ off by default — see below |
| Projectile Transparent Draw-Order Interleaving | ✅ |
| Hardware Ray Tracing Infrastructure (BLAS/TLAS, RT pipeline + SBT, "RT Debug" view) | ✅ RTX-class GPU required, view off by default — see below |
| Ray-Traced Shadows (primary + shadow ray, shadow-map fallback at LOD silhouettes) | ✅ RTX-class GPU required, off by default — see below |
| One-Bounce Ray-Traced Diffuse GI (denoised, irradiance-cubemap fallback) + optional ground plane | ✅ RTX-class GPU required, off by default — see below |

*Transparency: `RenderSettings::gridAlpha()` selects alpha blending,
`refractionEnabled()`/`refractionIOR()` select real screen-space
refraction instead (sampling the previous frame's composited scene — see
`docs/TECHNICAL_NOTES.md` §45), and `mixedMaterialsEnabled()` lets a
configurable subset of the grid (every Nth instance) use whichever of
those two is selected while the rest stays opaque brick (§46). All three
plus correct back-to-front sorting and projectile draw-order (§47) are
tunable live from the "GPU Culling Stats" ImGui window's Transparency
section, default off/opaque so the out-of-the-box look is unchanged.*

*Ray tracing (Phase 24) is the first step toward ray-traced global
illumination. On a GPU with `VK_KHR_ray_tracing_pipeline`, the renderer
prefers that GPU, builds BLAS/TLAS every frame from the live grid, and the
"RT Debug" ImGui window can show a ray-traced instance-ID view to check
the TLAS against the raster Viewport. Phase 25 adds ray-traced hard
shadows: the "Lighting" window's "Shadows" combo switches between the
shadow map (default) and one RT shadow ray per pixel, with the shadow map
still used wherever RT and raster disagree about the visible surface.
Phase 26 adds one-bounce diffuse global illumination: the "Indirect
diffuse" combo replaces the irradiance cubemap with 1-16 ray-traced
bounce rays per pixel, and a "Ground plane" checkbox adds a red-clay floor
whose color bleeds onto the monkeys. Phase 27 denoises the GI (temporal
accumulation with per-object motion, then an à-trous filter; on by default
with RT GI), so it is noisy only while a light slider is dragged. Without RT support (or with `RENDERER_DISABLE_RT=1`), every RT
feature is skipped, the Shadows and Indirect diffuse options are greyed
out, and rendering is unchanged. See `docs/TECHNICAL_NOTES.md` §48-§50 and §53.*

*Textures are off by default: an "Enable Textures" checkbox (also in "GPU
Culling Stats") switches material texture sampling on, reproducing the
brick material above; off shows the same real lighting/shadows/IBL with
flat push-constant-only shading instead — a deliberate on-demand
comparison, not a claim that flat shading is the better permanent
default. See `docs/TECHNICAL_NOTES.md` §44.*

---

## Architecture

```
Application               input polling, deltaTime, world-sim tick
├── Camera                WASD + mouse-look
└── VulkanContext         device, swapchain, renderpass, pipeline,
    │                     PBR lighting (SceneData UBO + material push
    │                     constants); owns RenderSettings, the CPU
    │                     SceneSimulation (grid collision/scatter,
    │                     mouse-fired projectile) and the shadow / IBL /
    │                     culling / ray-tracing resource groups
    └── FrameRenderer     per-frame sync, command recording; owns the
        │                 ImGui backend (ImGuiLayer) and DebugPanels
        └── FrameGraph    DAG of render passes across 5 stages
            ├── GPUCullingPass  [Compute] coarse per-cluster frustum test,
            │                   then fine per-object frustum test + LOD
            │                   selection (screen-space projected size)
            ├── RayTracingPass  [RayTracing, Phase 24-27] per-frame TLAS
            │                   rebuild + one-bounce GI rays + GI denoiser
            │                   (compute) + RT Debug view or RT shadow
            │                   rays (only when RT is available and one
            │                   of them is enabled)
            ├── ShadowPass      [Shadow, own render pass] depth-only draw
            │                   of all instances from the light's view
            ├── GeometryPass    [Graphics] skybox (procedural-sky cubemap)
            │                   + grid (3× indirect draw, one per LOD) +
            │                   projectile (1× direct draw), Cook-Torrance
            │                   direct shading + shadow sampling + full
            │                   split-sum image-based ambient (diffuse
            │                   irradiance + specular prefilter/BRDF LUT)
            ├── LightingPass    (placeholder, not yet used)
            ├── PostProcess     (placeholder, not yet used)
            └── ImGuiPass       [UI, own render pass] dockable "Viewport"
                                window showing GeometryPass's output +
                                stats overlay + live lighting/shadow
                                sliders + shadow map / RT debug previews, all
                                docked beside the Viewport, not overlapping
                                it (GeometryPass renders to an offscreen
                                target, not directly to the swapchain)
```

The FrameGraph resolves pass execution order via **Kahn's algorithm** at build time,
catching dependency cycles before the first frame runs. See `docs/architecture/overview.md`
for the full per-frame breakdown, including the world-simulation steps that run in
`Application::mainLoop()` before `FrameRenderer::drawFrame()` is even called.

---

## Requirements

### 1. Vulkan SDK

Download: https://vulkan.lunarg.com/sdk/home
Tested version: `1.4.350.0`

Install with:
- GLM headers
- Debug shader toolchain
- VMA header

Verify:
```bash
vulkaninfo
```

### 2. C++ Compiler

**Windows (recommended)**
- Visual Studio 2022 with "Desktop development with C++"
- Windows 10/11 SDK

**MinGW** (experimental, not actively tested)

### 3. CMake

Version ≥ 3.20

```bash
cmake --version
```

---

## Clone

This repo uses **git submodules** (GLFW, GLM).

```bash
git clone --recursive https://github.com/Gavin-Dementia/vulkan-gpu-pipeline.git
```

If already cloned without `--recursive`:

```bash
git submodule update --init --recursive
```

---

## Build

```bash
cmake -S . -B build
cmake --build build
```

Executable: `build/bin/app.exe`, for every configuration (Debug and Release overwrite each other). Visual Studio's "Open Folder" workflow outputs to `out/build/<preset>/bin/app.exe` instead.

Shaders are compiled automatically via `glslc` during the build step.
Assets are copied to `build/bin/assets/` automatically. The relative
`assets/`/`shaders/` paths resolve from the working directory, so run the
executable from its own folder, `build/bin` (double-clicking it does that).

---

## Dependencies

This project vendors all third-party libraries inside the `third_party/` directory.

### Third-party Directory

```text
third_party/
├── glfw/
├── glm/
├── imgui/
├── stb/
└── tinyobjloader/
```

| Library | Purpose | Management |
|---|---|---|
| Vulkan SDK | Graphics API | System installation |
| GLFW | Window creation & Vulkan surface | Git submodule (`third_party/glfw`) |
| GLM | Mathematics library | Git submodule (`third_party/glm`) |
| Dear ImGui | Runtime debugging UI | Git submodule (`third_party/imgui`) |
| stb | Image loading (`stb_image`) | Source included (`third_party/stb`) |
| tinyobjloader | Wavefront OBJ mesh loader | Header-only (`third_party/tinyobjloader`) |

The Vulkan SDK must be installed on the system. All other dependencies are bundled with the repository.

### Dependency Strategy

- **Git submodules** are used for actively maintained external libraries (GLFW, GLM, Dear ImGui).
- **Single-header or lightweight libraries** (stb, tinyobjloader) are included directly to simplify integration and reduce external dependencies.

---

## Asset Credits

- `assets/suzanne_pbr.obj` (LOD0's mesh as of Phase 8 milestone 2, texture-based
  PBR materials) is a UV/normal-mapped re-export of Blender's Suzanne mascot
  primitive, sourced from
  [opengl-tutorials/ogl](https://github.com/opengl-tutorials/ogl/blob/master/tutorial17_rotations/suzanne.obj)
  (`tutorial17_rotations/suzanne.obj`) — used because this project's own
  original `suzanne.obj` mesh has no UV data. See `docs/TECHNICAL_NOTES.md`
  §25 for why.
- `assets/suzanne_lod1_uv.obj`/`suzanne_lod2_uv.obj` (Phase 23) are
  Blender-decimated derivatives of `suzanne_pbr.obj` above, made to close
  the same UV gap for LOD1/LOD2 — see `docs/planning/roadmap.md`'s Phase 8/Phase 23
  notes.
- `assets/test_texture.png`/`normal.png`/`metallic_roughness.png`/`ao.png`
  (Phase 20) are derived from [ambientCG](https://ambientcg.com)'s
  [Bricks097](https://ambientcg.com/a/Bricks097) material (CC0 1.0
  Universal — public domain, no attribution required, credited here
  anyway): real photogrammetry Color/NormalGL/Roughness/AmbientOcclusion
  maps, resized to 512×512, with `metallic_roughness.png` combining the
  Roughness map (G channel) with a constant-0 metalness (B channel) —
  physically correct for a non-metal brick material, not a fabricated
  value. Replaces Phase 8 milestone 2's self-generated flat/gradient
  placeholders. See `docs/TECHNICAL_NOTES.md` §42 for the full sourcing
  and channel-combination process.

---

## Controls

| Input | Action |
|---|---|
| `W` `A` `S` `D` | Move horizontally |
| `Space` | Move up |
| `Left Ctrl` | Move down |
| Mouse | Look around (cursor is captured by default) |
| Left click | Fire the projectile at the grid |
| `R` | Reset the grid to its original formation |
| `T` | Pause / resume the grid's spin |
| Hold `Shift` | Reveal the cursor to interact with the ImGui windows (stats overlay, lighting/shadow-bias sliders, Shadows: Shadow map / Ray traced, Indirect diffuse: IBL / Ray traced, ground plane, shadow map + RT debug previews) |
| `Esc` | Quit |

---

## Expected output

```
[Vulkan] Instance created successfully
[Vulkan] Surface created successfully
[VulkanDevice] Using <GPU name> (ray tracing: on|off)
[Vulkan] Swapchain created successfully
Image count: 3
[Texture] loaded assets/test_texture.png (512x512)
[Texture] loaded assets/normal.png (512x512)
[Texture] loaded assets/metallic_roughness.png (512x512)
[Texture] loaded assets/ao.png (512x512)
[VulkanContext] IBL: environment + diffuse irradiance + specular prefilter + BRDF LUT baked, skybox pipeline ready
[ObjLoader] 590 unique vertices, 2904 indices (from assets/suzanne_pbr.obj), recentered by (...), bounding radius ...
[ObjLoader] 215 unique vertices, 867 indices (from assets/suzanne_lod1_uv.obj), recentered by (...), bounding radius ...
[ObjLoader] 80 unique vertices, 228 indices (from assets/suzanne_lod2_uv.obj), recentered by (...), bounding radius ...
[RT] shadows unavailable: push constant limit  (only on a GPU with maxPushConstantsSize < 144)
[RT] GI unavailable: push constant limit       (only on a GPU with maxPushConstantsSize < 192)
[RT] BLAS built: 968 / 289 / 76 triangles      (only when ray tracing is on)
...
Vulkan Context initialized
[FrameRenderer] initialized (FrameGraph Stage B)
Application initialized
Application mainLoop
```

A window opens rendering the Suzanne model with GPU-driven frustum culling, dynamic LOD
switching, Cook-Torrance PBR lighting with shadow mapping (optionally ray-traced
shadows and one-bounce GI on an RT GPU), and a mouse-fired projectile that scatters the grid on impact.

