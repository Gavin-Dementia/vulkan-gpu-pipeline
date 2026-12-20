# Architecture Overview

This document describes the high-level architecture of the renderer.

> Superseded the original Phase-0-era version of this file (Instance/
> Surface/Device/Swapchain only). See `TECHNICAL_NOTES.md` for the
> decision-by-decision rationale behind each piece below.

---

## Current Architecture

```
Application                     — input polling, deltaTime, world-sim tick
├── Camera::processInput()        WASD + Space/Ctrl + mouse-look (Shift reveals cursor for UI)
├── scene().projectile().launch()/update() left-click fires, straight-line flight
├── VulkanContext::updateInstanceSimulation()
│                                  scene().update(): velocity+damping
│                                  integration, projectile-vs-grid blast,
│                                  mutual instance pushout (SceneSimulation,
│                                  CPU only); then re-uploads culling().objectBuffer()
│                                  every frame
├── scene().updateSpin()          accumulated angle, T pauses/resumes
└── VulkanContext
    ├── settings()              RenderSettings — UI-tunable plain values
    │                            (light, LOD thresholds, material/RT
    │                            toggles), TECHNICAL_NOTES §51
    ├── scene()                 SceneSimulation — CPU scene simulation
    │                            (instances, spin, collision params,
    │                            deltaTime clamp, projectile), §51 step 2
    ├── shadow() / ibl() / culling() / rt()
    │                            ShadowResources / IblResources /
    │                            CullingResources / RayTracingResources —
    │                            GPU resource groups (vulkan/context/),
    │                            §51 steps 3-4
    ├── initCore()              instance → device → swapchain → depth →
    │                            renderpass → pipeline (+ push-constant
    │                            range) → framebuffer; sceneDataBuffer_ +
    │                            2 descriptor sets (grid, projectile)
    ├── initSceneData()         3× OBJ load (LOD0/1/2), vertex/index
    │                            buffer per LOD, 7×7×7 instance grid,
    │                            1-entry projectile instance buffer,
    │                            GroundPlane (Phase 26, optional floor)
    └── initCullingResources()  shared object buffer (343 bounding
                                 spheres, re-uploaded every frame — see
                                 "Grid collision + scatter" below), 3×
                                 {visible-instance buffer, indirect draw
                                 buffer} — one pair per LOD, frustum
                                 uniform buffer, compute descriptor set
                                 (8 bindings), compute pipeline
        └── FrameRenderer
            └── FrameGraph (DAG, Kahn's algorithm)
                ├── GPUCullingPass   [Compute stage] — coarse per-cluster
                │                     frustum test, then fine per-object
                │                     frustum test + distance-based LOD
                │                     fan-out (see "Hierarchical /
                │                     two-stage GPU culling" below)
                ├── RayTracingPass   [RayTracing stage, Phase 24, outside
                │                     any render pass; skipped unless RT is
                │                     available AND ("RT Debug" is on OR
                │                     Shadows = Ray traced OR Indirect
                │                     diffuse = Ray traced)] — per-frame
                │                     TLAS rebuild + one camera ray per
                │                     pixel into the RT output image; in
                │                     RT-shadows mode (Phase 25) also one
                │                     shadow ray per hit; in RT-GI mode
                │                     (Phase 26) a second trace writes the
                │                     GI image (see "Ray tracing" below)
                ├── ShadowPass       [Shadow stage, own render pass +
                │                     fixed-resolution framebuffer] —
                │                     depth-only draw of all instances
                │                     from the light's point of view
                ├── GeometryPass     [Graphics stage, depends on
                │                     CullingPass + ShadowPass, renders
                │                     into the offscreen sceneFramebuffer_,
                │                     NOT the swapchain] — per-draw
                │                     material push constant + 3 indirect
                │                     draws (grid LODs) + 1 direct draw
                │                     (projectile, if active), sampling
                │                     the shadow map for occlusion
                └── ImGuiPass        [UI stage, own render pass = the
                                      swapchain's] — dockable "Viewport"
                                      window (samples GeometryPass's output)
                                      + stats overlay + live lighting/shadow
                                      sliders + shadow map debug preview,
                                      all docked beside the Viewport rather
                                      than overlapping it (see "Dockable
                                      viewport" below); the windows are
                                      drawn by DebugPanels (ui/, §51
                                      step 5)
```

> The 3-LOD fan-out (one `{visible-instance, indirect draw}` pair per
> LOD, selected by camera distance inside the culling shader) replaced
> an earlier single-output design — see `TECHNICAL_NOTES.md` §15 for
> the pivot's rationale.

---

## Module Responsibilities

### Application

Responsible for:
- Application lifecycle
- Main loop, deltaTime computation
- Window ownership
- Driving `Camera::processInput()` each frame, then immediately syncing
  `ImGuiConfigFlags_NoMouse` with `Camera::cursorVisible()` every frame —
  see `TECHNICAL_NOTES.md` §27 for why this has to happen every frame,
  not just on the Shift transition
- Polling (not callback-based) left-click input to launch `Projectile`,
  gated on `!ImGui::GetIO().WantCaptureMouse` — see `Projectile` below
  for why polling instead of a GLFW callback
- Polling Escape each frame to quit (alongside the existing
  `glfwWindowShouldClose` check)
- Polling **R** (reset grid formation) and **T** (pause/resume grid
  spin), both edge-detected the same way as the click trigger, and
  driving `VulkanContext::updateInstanceSimulation()`/`scene().updateSpin()`
  every frame (world-simulation state, not rendering state — kept here
  rather than inside a `FrameRenderer` pass)
- Pausing the whole loop (`glfwWaitEvents()`, skipping `drawFrame()`
  entirely) whenever the framebuffer reports 0×0 — a minimized window —
  since Phase 17's live-resized swapchain (see below) can't build a
  valid 0-sized swapchain and there's nothing to render to it anyway

Not responsible for:
- Vulkan resource management

### VulkanContext

Central manager of Vulkan subsystems. Split into three init phases to
avoid a single god-function (`init()` originally grew to ~150 lines
before this split — see `TECHNICAL_NOTES.md` §11):

- `initCore()` — instance, surface, device, swapchain, depth buffer,
  render pass, graphics pipeline, framebuffer, plus a second UBO +
  descriptor set (`projectileUniformBuffer_`/`projectileDescriptor_`)
  for the mouse-fired projectile — see `TECHNICAL_NOTES.md` §17 for why
  it can't share the grid's UBO — and a shared `sceneDataBuffer_`
  (light + camera data, `TECHNICAL_NOTES.md` §19) created *before* both
  descriptor sets, since both reference it at binding 2. Also creates the
  shadow map's image/view/sampler (`shadow_.createMap()`, before both
  descriptor sets, which bind it at binding 3) and, after the main
  pipeline/framebuffer, its depth-only render pass, fixed-resolution
  framebuffer, and pipeline (`shadow_.createPass()`) — see "Shadow
  mapping" below
- `initSceneData()` — OBJ mesh loading + deduplication for 3 LOD meshes
  (`suzanne_pbr.obj`, `suzanne_lod1_uv.obj`, `suzanne_lod2_uv.obj`), vertex/index
  buffer upload per LOD, 7×7×7 instance grid generation, plus a 1-entry
  `projectileInstanceBuffer_` (binding-1 translation for the projectile)
- `initCullingResources()` — one shared object bounding-sphere buffer
  (343 entries, not duplicated per LOD), 3 parallel sets of
  {visible-instance buffer, indirect draw buffer} — one set per LOD
  level — frustum uniform buffer, compute descriptor set (8 bindings),
  compute pipeline. The per-LOD pairs stay in `lods_[]`; everything
  else is `culling_` (`CullingResources`, see below), created by
  `culling_.createBuffers()` before the LOD pairs and
  `culling_.createPipelines()` after. The initial object buffer is filled from
  `scene().positions()` — `initSceneData()` hands the grid's rest
  positions to `SceneSimulation::init()`, which keeps them for
  `resetInstanceFormation()` (see "Grid collision + scatter" below).

**Settings vs. resources (split step 1, `TECHNICAL_NOTES.md` §51).**
The UI-tunable render settings — light direction/color/intensity,
shadow bias, LOD screen-size thresholds, grid alpha, transparency sort,
textures, refraction + IOR, mixed materials + stride, ground plane
on/off + albedo, and the RT debug/shadow/GI toggles — live in a
header-only `RenderSettings` (`include/vulkan/RenderSettings.h`) that
`VulkanContext` owns and exposes as `settings()`; every getter/setter
keeps its name and clamp. `VulkanContext` keeps the GPU resources those
settings select (the RT capability checks are `rt().ready()`,
`rt().shadowsAvailable()`, `rt().giAvailable()` since split step 4), and
`resetLod2ScreenSizeToMeshDefault()` (it needs the mesh triangle
counts). Per-frame readback stats (LOD/cluster visible counts, GPU
timing) are not here at all: they are a `FrameStats` member of
`FrameRenderer` (`include/vulkan/frame/FrameStats.h`), written by
`readbackFrameStats()` and read by `DebugPanels::draw()` (the ImGui
debug windows, `ui/DebugPanels`, split step 5).

**Scene simulation (split step 2).** The CPU simulation — the grid's
rest formation, live positions and blast velocities, the shared spin,
collision radius, restitution, the deltaTime clamp and the projectile —
lives in `SceneSimulation` (`include/core/SceneSimulation.h`, no Vulkan),
owned by `VulkanContext` and exposed as `scene()`.
`VulkanContext::updateInstanceSimulation(dt)` is a thin wrapper:
`scene_.update(dt)`, then the `culling_.objectBuffer()`/`clusterBuffer()`
uploads.
`buildRtInstances()` and `lightViewProj()` read through `scene_`.
`boundingSphereRadius_` stays in `VulkanContext` (mesh-derived, also used
for culling); `SceneSimulation` keeps a copy for its separation distance.

**Resource sub-objects (split steps 3-4).** Four GPU resource groups are
classes in `include/vulkan/context/`, owned by `VulkanContext` as value
members and exposed as `shadow()`, `ibl()`, `culling()`, `rt()`. Each takes its
inputs as arguments and never reaches back into `VulkanContext`;
`VulkanContext` calls their create/destroy at the same points as when
the members were its own; destroy order is unchanged, and the only
creation-order change is that the culling buffers are now allocated
before the per-LOD buffers (independent allocations, see
`TECHNICAL_NOTES.md` §51).
- `ShadowResources` — shadow map + depth-only render pass, framebuffer,
  pipeline. Two-phase: `createMap()` early in `initCore()` (the grid,
  projectile and ground-plane descriptor sets bind the map),
  `createPass()` later. `lightViewProj()` stays in `VulkanContext`.
- `IblResources` — environment/irradiance/prefiltered cubemaps, BRDF LUT,
  skybox descriptor, IBL descriptor (set 1). `bake(device, pool,
  lightDirection)` is the whole one-shot bake; `createDescriptor()` takes
  the RT shadow/GI images, which stay in `VulkanContext` and are created
  between the two calls. `resizeSceneTarget()` refreshes bindings 3/4
  through `ibl().descriptor().updateRtImages()`. The live
  `skyboxPipeline_` stays in `VulkanContext` with the other
  viewport-baked pipelines that `resizeSceneTarget()` rebuilds.
- `CullingResources` — object buffer, camera/light frustum UBOs, the
  shadow pass's light-culled instance set, the cluster buffers, the
  compute descriptor set and the fine/coarse/sort compute pipelines.
  The per-LOD visible/indirect buffers stay in `LODMesh` (they are the
  geometry pass's vertex input); `createPipelines()` receives their
  handles as `CullingLodBuffers`.
- `RayTracingResources` (step 4) — BLAS x3, TLAS, the RT shadow and GI
  output images, RT descriptor sets, geometry table, debug/shadow/GI
  pipelines, and `ready()`/`shadowsAvailable()`/`giAvailable()`.
  Created at the old points: `createImages()` in `initEnvironment()`
  (unconditional, IBL bindings 3/4), `buildBlas(lod)` inside
  `initSceneData()`'s LOD loop, `create()` after the ground plane (RT
  only; takes the geometry table entries and the IBL cubemap views).
  `resizeSceneTarget()` calls `recreateImages()`. `buildRtInstances()`
  stays in `VulkanContext` (scene + settings + ground plane → TLAS
  instances), and `VulkanContext::writeRtDescriptors()` only forwards the
  IBL cubemaps to `rt_.writeDescriptors()`.

### Grid collision + scatter (Phase 7 milestone 2)

`objectBuffer_` — the same 343-entry bounding-sphere buffer
`culling.comp` already reads every dispatch for visibility/LOD — is now
re-uploaded every frame from CPU-simulated positions instead of once at
startup. Zero compute shader or descriptor changes: `culling.comp` has
no separate concept of a "static" position, so making the upload
per-frame is a purely CPU-side change (cheap thanks to `VulkanBuffer`'s
persistent mapping). See `TECHNICAL_NOTES.md` §20 for the full
rationale and the framerate-independent damping formula; §20's original
discrete-collision tradeoff (point check, not swept) is closed by §41.

- `VulkanContext::updateInstanceSimulation(deltaTime)` — called once per
  frame from `Application::mainLoop()` (not from a `FrameRenderer` pass
  lambda — this is world-simulation state, not rendering state, and
  keeps `deltaTime` where it already lives). Runs `SceneSimulation::
  update()` (everything below up to the re-upload) and then re-uploads
  the GPU buffers. Integrates
  `instanceVelocities_` into `instanceCurrentPositions_` with damping,
  sweeps the active projectile's `[previousPosition(), position()]`
  segment (not just its end-of-frame point, see §41) against every
  instance's collision sphere (cheap `O(343)`, using `SceneSimulation::
  collisionRadius_` —
  a gameplay-tunable value independent of `boundingSphereRadius_`, the
  render/culling radius `culling.comp` uses; they start equal but can
  diverge), and on the *earliest* hit along that segment applies a radial
  blast impulse (falloff by distance from the actual impact point, not
  wherever the projectile ended up this frame, `+=`'d so overlapping
  blasts compound) to every instance within a blast radius, then stops
  the projectile. Also resolves **mutual instance-vs-instance
  overlap** every frame (`O(n²)` unique pairs, single pass) — without it,
  scattered instances settling near each other or near still-resting
  neighbors visibly clip through one another, since the grid's rest
  spacing leaves only ~0.02 units of margin between adjacent instances to
  begin with. A hybrid response as of §30: an equal-mass, restitution-
  scaled velocity impulse along the contact normal (only applied while a
  pair is actually approaching) provides the visible bounce/deflection,
  paired with a lighter positional-correction term (down from the
  original pure-pushout's 30%/side to 10%/side) that only mops up
  resting overlap an impulse alone can't resolve. `restitution()`/
  `setRestitution()` (default `0.3f`) is runtime-tunable via the "GPU
  Culling Stats" ImGui window's "Collision" section, same reasoning as
  `lod1ScreenSize()`/`lod2ScreenSize()`. See `TECHNICAL_NOTES.md` §21/§30.
- `SceneSimulation::resetInstanceFormation()` — restores
  `instanceCurrentPositions_` from the permanent `restPositions_` rest
  formation and zeroes all velocities. Triggered by an edge-detected
  **R** keypress in `Application::mainLoop()`.
- `SceneSimulation::spinAngle()`/`updateSpin()`/`toggleSpinPaused()` — the
  grid's shared rotation now advances an accumulated angle instead of
  reading `glfwGetTime()` directly, so a **T**-key pause/resume (added
  alongside this feature) freezes/resumes smoothly instead of snapping.

### Projectile

Plain C++ class (no Vulkan includes), owned as a value member of
`SceneSimulation` (`context->scene().projectile()`; it was a
`VulkanContext` member until split step 2), mirroring `Camera`'s shape. `launch(origin, direction,
speed)` sets it flying; `update(deltaTime)` records the pre-move
position into `previousPosition_` before integrating position at
constant velocity, and deactivates it after a fixed lifetime (~5s), or
immediately via `stop()` on grid impact (see "Grid collision + scatter"
above). `previousPosition()` exposes that pre-move point alongside the
existing `position()`, so `SceneSimulation::update()` can sweep the
segment between them against the grid instead of testing only the
post-move point (§41). Rendered by reusing LOD2's mesh + its own
UBO/descriptor set/instance buffer (see `TECHNICAL_NOTES.md` §17); drawn
with a plain `vkCmdDrawIndexed` inside `GeometryPass`, guarded by
`isActive()` — no new `FrameGraph` pass.

### Lighting (PBR, both milestones)

Cook-Torrance BRDF (GGX distribution, Smith geometry, Fresnel-Schlick),
one directional light. Two pieces of data, two different mechanisms —
see `TECHNICAL_NOTES.md` §19 for why:
- `SceneData` (light direction, light color+intensity, camera position)
  — a UBO at **binding 2** on the existing graphics descriptor set,
  shared by every material (both `descriptor_` and `projectileDescriptor_`
  reference the same `sceneDataBuffer_`), updated once per frame.
- `MaterialPushConstants` (albedo, metallic, roughness) — a fragment-
  stage **push constant**, re-issued via `vkCmdPushConstants` right
  before each draw call, since it's pipeline state that persists across
  draws in the same command buffer rather than per-draw-scoped like a
  descriptor set. Milestone 2 kept this mechanism as a *factor*
  multiplying the new textures below, rather than replacing it, so grid
  vs. projectile still look visually distinct sharing one `Material`.

Milestone 2 (see `TECHNICAL_NOTES.md` §25) added real textures behind
those flat values:
- `Material` (`include/vulkan/texture/Material.h`) — bundles 4
  `VulkanTexture` instances (albedo/normal/metallic-roughness/AO).
  `VulkanContext::material_` is the one shared instance both
  `descriptor_` and `projectileDescriptor_` bind, same "reuses the
  single shared texture" pattern milestone 1 already used for the lone
  albedo texture.
  `VulkanTexture::create()` gained a `VkFormat` parameter: albedo stays
  `VK_FORMAT_R8G8B8A8_SRGB` (color data, sRGB→linear on sample);
  normal/metallic-roughness/AO use `VK_FORMAT_R8G8B8A8_UNORM` (non-color
  data must not be gamma-decoded).
- `VulkanDescriptor` grew from 4 to 7 bindings (4 = normal, 5 =
  metallic-roughness, 6 = AO, all fragment-stage combined-image-samplers).
- `triangle.frag`: metallic/roughness sample a glTF-convention
  metallic-roughness map (G = roughness, B = metallic), multiplied by the
  existing push-constant factors. AO multiplies the ambient term only
  (the direct term already has its own occlusion source, the shadow map
  — same "don't double up two different occlusion signals" discipline as
  `calcShadow()` touching only `Lo`). Normal mapping reconstructs a
  per-pixel tangent frame from `dFdx`/`dFdy` on world position and UV
  (Schuler's derivative-based technique) instead of a precomputed tangent
  vertex attribute — no `Vertex`/`ObjLoader` changes needed, at the cost
  of needing a guard for meshes with no real UV variation (see §25's NaN
  bug writeup).
- LOD0 loads a new asset, `assets/suzanne_pbr.obj` — a UV/normal-mapped
  re-export of the same base Suzanne mesh, since the original had zero
  UV data. LOD1/LOD2 are unchanged (still UV-less, sample a constant
  texel) — a known, explicitly accepted gap, not a regression.
- **Phase 20** (`TECHNICAL_NOTES.md` §42): the 4 texture files themselves
  went from self-generated flat/gradient placeholders to a real CC0
  material (ambientCG's `Bricks097`, see README's Asset Credits) —
  `VulkanTexture::create()`'s format split above, `VulkanDescriptor`'s
  bindings, and `triangle.frag`'s sampling logic are all untouched; only
  the PNG file contents changed.

Tunable at runtime via an ImGui "Lighting" window (direction/color/
intensity/shadow-bias sliders) — `DebugPanels::draw()` (called from
`FrameRenderer`'s `ImGuiPass`) mutates `context->settings()`
(`RenderSettings`) directly.

### Image-Based Lighting (Milestones 1-3: cubemap infra + procedural sky + diffuse irradiance + specular prefilter/BRDF LUT)

Closes the roadmap's "IBL / environment lighting" gap entirely — staged
across multiple milestones (see `TECHNICAL_NOTES.md` §33/§34/§35).

- `VulkanCubemap` (`include/vulkan/texture/VulkanCubemap.h`) — this
  project's first cube image: one `VK_IMAGE_VIEW_TYPE_CUBE` view for
  sampling (`samplerCube`) plus, per mip level, 6 `VK_IMAGE_VIEW_TYPE_2D`
  single-layer views for use as render-pass color attachments (Vulkan
  render passes attach 2D views per subresource, not cube views).
  `mipLevels` defaults to 1 (still what `environmentCubemap_`/
  `irradianceCubemap_` use) but is a real parameter as of Milestone 3,
  which extended it for `prefilteredCubemap_`'s 5-mip chain.
- `VulkanContext::initEnvironment()` (since split step 3 the bake itself
  is `IblResources::bake()`, which `initEnvironment()` calls, and the
  cubemaps are `ibl_` members) — called right after `initCore()`,
  before `initSceneData()`/`initCullingResources()`. Creates the
  persistent `environmentCubemap_` (512×512/face,
  `VK_FORMAT_R16G16B16A16_SFLOAT` — HDR-capable, the sun highlight is
  deliberately >1.0), then does a 6-draw one-shot bake into it using
  locally-scoped (not `VulkanContext`-owned) render pass/framebuffer/
  pipeline resources, reusing the exact one-shot command buffer pattern
  `VulkanTexture`'s setup-time layout transitions already established.
- `VulkanRenderPass::createColorOnly()` / `VulkanFramebuffer::
  createColorOnly()` — new no-depth variants alongside the existing
  `create()`/`createDepthOnly()`/`createOffscreenColor()` methods, for
  the bake's pure per-pixel-function render pass.
- `shaders/fullscreenTriangle.vert` — a `gl_VertexIndex`-driven
  fullscreen triangle, no vertex buffer, no uniform input. Shared
  (compiled once) by both the bake pipeline
  (`VulkanEnvCapturePipeline` + `shaders/envCapture.frag`, the
  procedural sky function) and the live skybox pipeline
  (`VulkanSkyboxPipeline` + `shaders/skybox.frag`, samples the baked
  cubemap) — a deliberate reuse, since nothing in it is pipeline-specific.
- Direction reconstruction (both the bake capture and the live skybox)
  uses `inverse(viewProj) * ndc`, not hand-derived per-face basis
  vectors — self-consistent by construction, see `TECHNICAL_NOTES.md`
  §33 for why this replaced an earlier basis-vector design.
- The live skybox draw is recorded inside `GeometryPass`'s existing
  lambda (`FrameRenderer.cpp`), first, before the grid's pipeline bind —
  no new `FrameGraph` pass. `depthTestEnable`/`depthWriteEnable` both
  `false`, so the grid's own depth test afterward overdraws it wherever
  geometry exists, with no z-value trickery needed.

**Milestone 2 (diffuse irradiance convolution):**

- `irradianceCubemap_` (32×32/face — diffuse irradiance is extremely
  low-frequency after cosine-weighted convolution, no need for
  `environmentCubemap_`'s 512×512) baked by
  `VulkanIrradiancePipeline` + `shaders/irradianceConvolve.frag` (the
  standard cosine-weighted hemisphere Riemann-sum integral), reusing the
  `inverse(viewProj)` direction-reconstruction technique and the same
  6-face capture table Milestone 1 already established.
- All bakes share **one command buffer, one submit** (extended further
  by Milestone 3 below): 6 environment-capture draws → a memory barrier
  → 6 irradiance-convolution draws (sampling the just-baked
  `environmentCubemap_` through `skyboxDescriptor_`) → a second barrier
  → 30 specular-prefilter draws (5 mips × 6 faces) → a barrier → 1 BRDF
  LUT draw → a barrier → submit. `initEnvironment()`'s call site moved
  from after `initCore()` to inside it (right after
  `sceneFramebuffer_.create()`, before `pipeline_.create()`) since
  `pipeline_.create()` needs `iblDescriptor_`'s layout.
- `SkyboxDescriptor` renamed to `CubeSamplerDescriptor` (its shape was
  always generic — one combined-image-sampler binding — reused for the
  live skybox draw, the irradiance-bake input, and the prefilter-bake
  input, all bound to `environmentCubemap_` via the same
  `skyboxDescriptor_` instance where applicable).
- `VulkanPipeline` grew a **second descriptor set** — this codebase's
  first multi-set pipeline layout. Set 0 = `descriptor_`/
  `projectileDescriptor_`'s existing material data; set 1 =
  `iblDescriptor_`, ambient-lighting data shared by every material
  (scene-wide, not per-object), bound once per frame in `GeometryPass`
  and left bound across the grid→projectile set-0 switch (Vulkan's
  descriptor-set binding-persistence rule). `VulkanDescriptor` itself
  needed zero changes.

**Milestone 3 (specular prefilter + BRDF LUT — Karis's split-sum
approximation, completing the ambient term):**

- `prefilteredCubemap_` (5 mips, 128×128 down to 8×8, roughness
  0.0/0.25/0.5/0.75/1.0) baked by 5 short-lived `VulkanPrefilterPipeline`
  instances (one per mip — this codebase has no dynamic-viewport-state
  precedent, every pipeline class bakes a static viewport) +
  `shaders/prefilterEnv.frag` (GGX-importance-sampled, `N=V=R`
  simplifying assumption).
- `VulkanBRDFLut` (`include/vulkan/texture/VulkanBRDFLut.h`, new) — a
  single 2D image+view+sampler (`R16G16_SFLOAT`, 512×512), baked by
  `VulkanBRDFLutPipeline` + `shaders/brdfLUT.frag`: a pure function of
  `(NdotV, roughness)`, needing no descriptor set or push constant at
  all (unlike every other bake here). Uses its own IBL-specific
  Schlick-GGX `k = roughness²/2`, deliberately different from
  `triangle.frag`'s direct-light `k = (roughness+1)²/8`.
- `IBLDescriptor` (`include/vulkan/descriptor/IBLDescriptor.h`, new, 3
  bindings: irradiance cubemap / prefiltered cubemap / BRDF LUT)
  replaces the single-binding `irradianceDescriptor_` as `pipeline_`'s
  set 1 entirely. (Phase 25 added binding 3, the RT output image, and
  Phase 26 binding 4, the RT GI image - see "Ray tracing".)
- `VulkanCubemap` fixed a real, previously-silent sampler bug in the
  process of gaining mip support: `minLod`/`maxLod` were never set
  (zero-initialized to 0), which clamps every sampled LOD to mip 0
  regardless of what a shader requests — harmless at 1 mip, would have
  been a real bug the moment `prefilteredCubemap_`'s 5 mips were sampled.
- `triangle.frag` gained `prefilteredMap`/`brdfLUT` (set 1, bindings 1-2)
  and a `specularIBL` term; upgraded `kS_ambient` from plain
  `fresnelSchlick` to the roughness-aware `fresnelSchlickRoughness`
  (used by both diffuse and specular ambient); `ambient =
  (diffuseIBL + specularIBL) * ao`.

### Shadow mapping

Classic shadow mapping for the single directional light — see
`TECHNICAL_NOTES.md` §22 for why this was chosen over an analytic
ray-sphere-occlusion alternative that would have reused `culling.comp`'s
existing bounding spheres.

- `VulkanShadowMap` — a fixed-resolution (2048×2048), sampled
  (`D32_SFLOAT`) depth image/view/sampler, independent of swapchain size
  since it's rendered from the light's point of view, not the camera's.
  Unlike `VulkanDepthBuffer` (the swapchain's own depth attachment, never
  sampled), this one is read by the main fragment shader.
- `VulkanRenderPass::createDepthOnly()` / `VulkanFramebuffer::
  createDepthOnly()` — depth-only variants (no color attachment, single
  fixed-size framebuffer rather than one per swapchain image) alongside
  the existing swapchain-oriented `create()` methods.
- `VulkanShadowPipeline` — a sibling to `VulkanPipeline`/
  `VulkanComputePipeline` (a new `FrameGraph` stage getting its own
  pipeline class is an established pattern here, from when compute
  culling was added). Vertex-only (no fragment stage, no color blend
  attachment), a `ShadowPushConstants` push constant (light view-
  projection + the same per-draw model rotation `triangle.vert` applies —
  a grid-spin desync bug without it, see `TECHNICAL_NOTES.md` §22).
- `FrameGraph::PassStage::Shadow` / `executeShadow()` — a third pass
  stage alongside `Compute`/`Graphics`, mirroring how `executeCompute()`
  already runs outside the main render pass with its own explicit
  wrapper in `FrameRenderer::drawFrame()` rather than trying to make one
  `RGPass` carry per-pass render-pass/framebuffer state.
- `VulkanContext::lightViewProj()` — the light's orthographic
  view-projection, single-sourced the same way `Camera::
  getProjectionMatrix()` is: eye placed opposite the light direction at a
  distance derived from a `sceneRadius` computed fresh every frame from
  `instanceCurrentPositions_` (max distance from the origin, plus
  `boundingSphereRadius_` margin, floored at `kMinSceneRadius = 24.0f` —
  the grid's rest-formation coverage) rather than the fixed constant it
  used to be, so a projectile blast (`updateInstanceSimulation()`'s
  scatter) that pushes instances outward grows the light's frustum to
  match instead of silently clipping them out of the shadow map — see
  `TECHNICAL_NOTES.md` §29. Looks at the origin, with a
  degenerate-`lookAt` guard (falls back to a different up-axis when the
  light points nearly straight down). Uses `glm::orthoRH_ZO()`, not
  `glm::ortho()` — see `TECHNICAL_NOTES.md` §22 for why the default GLM
  depth convention is silently wrong specifically for an orthographic
  matrix in this codebase (it's not `GLM_FORCE_DEPTH_ZERO_TO_ONE`, so
  `Camera`'s own perspective matrix has the same underlying mismatch, but
  gets away with it).
- `ShadowPass` (`FrameRenderer.cpp`) — draws the grid instances that
  survive light-frustum culling (see "Light-frustum culling for the
  shadow pass" below) via `vkCmdDrawIndexedIndirect`, plus the
  projectile directly (unculled) if active.
- `SceneData` gained `lightViewProj` (read by `triangle.vert`, which now
  also binds binding 2, previously fragment-only) and `shadowParams.x`
  (base shadow bias, ImGui-tunable). `triangle.frag` samples the shadow
  map (binding 3 on the graphics descriptor set) with a slope-scaled bias
  and 3×3 PCF, multiplying only the direct `Lo` term — the flat ambient
  term stays unshadowed.

### Light-frustum culling for the shadow pass

`ShadowPass` used to draw all `OBJECT_COUNT` instances unculled every
frame. It now reuses the same `culling.comp` dispatch `GPUCullingPass`
already runs for the camera path — see `TECHNICAL_NOTES.md` §28 for the
full rationale, including why the camera path's plane-extraction code
was re-verified as correct *before* reusing it for the light, and why a
naive reuse would have introduced a silent bug.

- `culling.comp` runs an independent 6-plane sphere test against the
  light's orthographic frustum for every object, unconditional on
  camera visibility (a shadow caster can be off-screen), and compacts
  survivors into a 4th `{ShadowVisible, ShadowIndirect}` output pair —
  same atomic-counter compaction shape as the 3 camera-visible LOD
  buckets.
- `FrustumPlanes::extractFromMatrix` (`include/vulkan/culling/
  Frustum.h`) gained a `zeroToOne` parameter (default `false`, camera
  call site unchanged) selecting the near-plane formula matching the
  source matrix's depth convention: `m[3]+m[2]` for GLM's default
  `[-1,1]` (the camera's `glm::perspective()`), `m[2]` alone for
  Vulkan's native `[0,1]` (the light's `glm::orthoRH_ZO()`, see "Shadow
  mapping" above). `GPUCullingPass` calls it with `zeroToOne=true` for
  the light frustum.
- `ComputeDescriptor` grew from 8 to 11 bindings (8: shadow-visible
  instance buffer, 9: shadow indirect-draw buffer, 10: light-frustum
  UBO — reuses the `FrustumPlanes` struct/layout, only `planes[6]` is
  meaningful for the light).
- `shadowVisibleInstanceBuffer()` / `shadowIndirectDrawBuffer()` /
  `lightFrustumBuffer()` (on `VulkanContext` then, `culling()` since
  split step 3) — new buffers,
  same `{visibleInstanceBuffer, indirectDrawBuffer}` shape a single
  LOD's already uses, sized for worst case (all `OBJECT_COUNT` visible),
  indexed by LOD0's index count (the shadow pass always draws LOD0
  geometry regardless of camera-side LOD selection).
- `ShadowPass` binds `shadowVisibleInstanceBuffer()` as its per-instance
  vertex input and issues `vkCmdDrawIndexedIndirect` against
  `shadowIndirectDrawBuffer()`, replacing the old direct
  `vkCmdDrawIndexed(..., OBJECT_COUNT, ...)` against `objectBuffer_`.
  The existing compute→graphics `VkMemoryBarrier` in
  `FrameRenderer::drawFrame()` already covers these new buffers (it's a
  blanket `SHADER_WRITE → VERTEX_ATTRIBUTE_READ | INDIRECT_COMMAND_READ`,
  not scoped to specific buffers) — no new barrier needed.

### Dockable viewport (Phase 11)

The 3 debug windows (`GPU Culling Stats` / `Lighting` / `Shadow Map`) used
to be plain `ImGui::Begin()` windows with no assigned position, cascading
on top of the rendered grid. See `TECHNICAL_NOTES.md` §24 for the full
tradeoff analysis (why not just reposition the windows, why not a custom
static `VkViewport` split, why not Qt) behind the approach below.

- `VulkanSceneColorTarget` — originally a fixed 1280×720, sampled
  (`VK_FORMAT_B8G8R8A8_SRGB`) color image/view, independent of swapchain
  size — same "sampled render target, own render pass" shape as
  `VulkanShadowMap`, just a color attachment instead of depth. Paired
  with its own `VulkanDepthBuffer` instance (`sceneColorDepth_`),
  separate from the swapchain's. Live-resizable as of Phase 16 (see
  below) — `create()` now takes `width`/`height` as runtime parameters.
- `VulkanRenderPass::createOffscreenColor()` — a third render-pass
  variant alongside `create()`/`createDepthOnly()`: color + depth
  attachments like `create()`, but the color attachment's final layout is
  `SHADER_READ_ONLY_OPTIMAL` (sampled by ImGui afterwards) instead of
  `PRESENT_SRC_KHR`.
- `FrameGraph::PassStage` gained a 4th value, `UI`, alongside
  `Compute`/`Shadow`/`Graphics` — same "a genuinely new render pass needs
  a new stage" extension this codebase already used once for `Shadow`
  (`docs/guides/setup.md` §8 documents this as the sanctioned pattern).
  `GeometryPass`/`LightingPass`/`PostProcess` stay `Graphics`, now
  understood as "the offscreen scene pass"; `ImGuiPass` moved to `UI`,
  the swapchain's own render pass — which now hosts *only* UI, no 3D
  geometry.
- `VulkanContext::pipeline_` (the geometry pipeline) targets the new
  `sceneRenderPass_`/`sceneColorTarget_.extent()` instead of the
  swapchain's `renderPass_`/extent — same shaders/descriptor layout, both
  extents happen to already be `1280×720`.
- `ImGuiPass` (since split step 5: `DebugPanels::draw()`) calls
  `ImGui::DockSpaceOverViewport()` plus a one-time
  `DockBuilder*` layout (Viewport centered, the debug windows - 3 then, 4 since Phase
  24's RT Debug - docked as
  a tabbed group on the right) so the first run already shows the
  intended layout. The scene color target is registered with
  `ImGui_ImplVulkan_AddTexture()` and displayed in a new "Viewport"
  window — the exact mechanism the Shadow Map debug preview already used
  (see "Shadow mapping" above), aimed at the main color output instead.
- `third_party/imgui` repointed from a non-docking commit to the
  `docking` branch (`ImGuiConfigFlags_DockingEnable` didn't exist
  before). No new source files.
- Originally fixed-resolution, not resized to the panel's pixel size —
  `ImGui::Image()` just scaled the existing texture to whatever size the
  panel ended up being. Live-resized as of Phase 16, see below.

### Live-resized viewport target (Phase 16)

Closes the fixed-resolution limitation the section above originally
shipped with — see `TECHNICAL_NOTES.md` §36 for the full design
(why `vkDeviceWaitIdle` and not a per-slot fence wait, why the resize is
detected in `ImGuiPass` but applied at the top of the *next* frame, why
no debounce).

- `VulkanContext::resizeSceneTarget(width, height)` — destroys and
  recreates `sceneFramebuffer_`/`pipeline_`/`skyboxPipeline_`/
  `sceneColorDepth_`/`sceneColorTarget_` at a new size (`pipeline_`/
  `skyboxPipeline_` need it since both bake a static `VkViewport` at
  creation time, this codebase's universal pipeline pattern — see §35's
  same finding for the specular prefilter's 5 pipeline instances).
  `sceneRenderPass_` is untouched (format/structure only, no extent).
  Clamps to a 64px floor itself; no-ops if the size already matches.
- `Camera::getProjectionMatrix(aspectRatio)` — the camera's old
  `ASPECT_RATIO` member (a `1280/720` compile-time constant) is gone; every call site
  (`GPUCullingPass`'s frustum construction, `GeometryPass`'s grid and
  projectile UBOs) recomputes the aspect ratio fresh each frame from
  `sceneColorTarget().extent()`. The screen-space LOD threshold's
  projection scale (`Tunable LOD thresholds` above) picked up the same
  fix, since it also read the target's height.
- `DebugPanels::draw()` (run by `ImGuiPass`) detects a size mismatch
  in the "Viewport" window (comparing `ImGui::GetContentRegionAvail()`
  against the current extent) and queues it (`resizePending_`/
  `pendingWidth_`/`pendingHeight_`); `FrameRenderer::drawFrame()` polls
  `takeResizeRequest()` at the very top of the next call, before any
  per-frame-slot state is touched, calls `resizeSceneTarget()`, then
  `DebugPanels::onSceneTargetResized()` re-registers `sceneViewportSet_`
  (and the RT/GI debug textures) with `ImGui_ImplVulkan_RemoveTexture`/
  `AddTexture` against the new `VkImageView`s and clears the request.

### Live-resized window / swapchain (Phase 17)

Closes the gap Phase 16 left open — that phase made the *docked Viewport
panel* live-resizable, but the GLFW window itself was still hard-coded
non-resizable, so an actual OS-level swapchain resize/recreate path
never existed anywhere in the codebase. See `TECHNICAL_NOTES.md` §39 for
the full design (the fence-reset-ordering fix in particular).

- `Application::init()` — the window is now created with
  `GLFW_RESIZABLE = GLFW_TRUE` instead of `GLFW_FALSE`.
- `VulkanContext::resizeSwapchain()` — destroys and recreates
  `framebuffer_`/`depthBuffer_`/`swapchain_` at the window's current
  framebuffer size (no width/height parameters — `VulkanSwapchain::
  create()` already re-queries the window itself). `renderPass_` is
  untouched (format/structure only, no extent — the same fact
  `resizeSceneTarget()` above already relies on). Unlike
  `resizeSceneTarget()`, no pipeline needs recreating here at all:
  `pipeline_`/`skyboxPipeline_` both target the offscreen
  `sceneRenderPass_`/`sceneColorTarget_` (Phase 11), never the swapchain,
  so neither has a `VkViewport` baked against swapchain extent to begin
  with. Blocks on `vkDeviceWaitIdle`, same "simplest correct
  implementation, no debounce" tradeoff as `resizeSceneTarget()`.
- `FrameRenderer::drawFrame()` checks for a needed resize at the very
  top of every frame, two independent ways: a direct
  `glfwGetFramebufferSize()` vs. swapchain-extent comparison (an
  ordinary window drag), and a `swapchainNeedsRecreate_` flag set when
  `vkAcquireNextImageKHR`/`vkQueuePresentKHR` themselves report
  `VK_SUBOPTIMAL_KHR`/`VK_ERROR_OUT_OF_DATE_KHR` (a stale swapchain from
  something other than a plain resize, e.g. a display mode change).
  `vkAcquireNextImageKHR` returning `VK_ERROR_OUT_OF_DATE_KHR` directly
  (mid-frame, not caught by the top-of-frame check) recreates
  immediately and returns without submitting, deferring the rest of that
  frame to the next `drawFrame()` call.
- `frame.inFlightFence` is now reset only *after* a successful acquire
  instead of before it — resetting first and then bailing out on an
  out-of-date acquire would leave the fence reset-but-never-signaled,
  hanging the next `vkWaitForFences()` call on that same frame slot
  forever.
- `FrameRenderer::recreateSwapchainResources()` — re-sizes
  `imagesInFlight`/`imageRenderFinished` to the (usually unchanged)
  swapchain image count (only actually recreating the owned
  `imageRenderFinished` semaphores if that count changed) and calls
  `ImGui_ImplVulkan_SetMinImageCount()`, since ImGui's Vulkan backend
  needs to know if the image count it was initialized with ever changes.
- `Application::mainLoop()` pauses via `glfwWaitEvents()` whenever the
  framebuffer is 0×0 (window minimized), skipping `drawFrame()` entirely
  until the window is restored — `VulkanContext::resizeSwapchain()`
  itself does no 0-size clamping, relying on this caller-side guarantee
  instead (the current codebase's only resize path that doesn't clamp
  its own input, since a minimized window has nothing to render to
  regardless).

### FrameRenderer

Owns per-frame synchronization (fence/semaphore pairs, double-buffered),
the `FrameGraph` instance, `FrameStats`, `DebugPanels` (`panels_`) and
the ImGui backend `ImGuiLayer` (`imgui_`, created first in `init()` and
destroyed last in `cleanup()`; owned by `VulkanContext` until
`TECHNICAL_NOTES.md` §52 M3).
`DebugPanels` (`include/ui/DebugPanels.h`, VulkanContext split step 5,
`TECHNICAL_NOTES.md` §51) is the ImGui debug UI: the default dock
layout, the Viewport / GPU Culling Stats / Lighting / Shadow Map / RT
Debug windows, their ImGui texture IDs and the Viewport's queued resize.
`ImGuiPass` only brackets it: `imgui_.beginFrame()`,
`panels_.draw(stats_)`, `imgui_.render(cmd)`. `rtShadowsActive()`/`rtGiActive()` (RT capability AND the
user toggle) live on `VulkanContext`, since both the passes and the
panels read them. `drawFrame()`:

0. Checks for a needed swapchain resize (window drag or a suboptimal/
   out-of-date flag from the previous frame's acquire/present — see
   "Live-resized window / swapchain" above) and, separately, a queued
   scene-target resize from the previous frame's `ImGuiPass` (see
   "Live-resized viewport target" above) — both applied here, before
   anything else this frame touches per-frame-slot state
1. Waits on the current frame's fence; reads back the *previous*
   frame's 3 LOD instance counts for the ImGui overlay (see
   `TECHNICAL_NOTES.md` §11 for why this happens here and not
   right after dispatch) and, if the GPU supports timestamp queries, that
   same frame slot's 5 GPU timestamps (converted to Culling/Ray Tracing/
   Shadow/Graphics/Total ms; the Ray Tracing marker was added in Phase 24) — same safe-readback timing as the LOD counts,
   since the fence wait already guarantees the slot's prior GPU work is
   done (see `TECHNICAL_NOTES.md` §23); acquires the next swapchain image
2. Resets this frame's timestamp query pool and writes timestamp 0
   (`TOP_OF_PIPE`), then records `executeCompute()` — runs outside any
   render pass; resets all 3 `IndirectDrawBuffer.instanceCount` to 0
   plus the shadow pass's own `shadowIndirectDrawBuffer_.instanceCount`,
   uploads the current frame's camera frustum *and* light frustum (see
   "Light-frustum culling for the shadow pass" above), dispatches the
   culling + LOD-select compute shader (reading whatever
   `Application::mainLoop()` already wrote into `objectBuffer_` this
   frame via `updateInstanceSimulation()`) — which also compacts
   light-frustum survivors into `shadowVisibleInstanceBuffer_`/
   `shadowIndirectDrawBuffer_`; writes timestamp 1 (`BOTTOM_OF_PIPE`)
3. Inserts a memory barrier (compute write → vertex/indirect read) —
   covers both the camera-side LOD buffers and the shadow pass's new
   ones, since it's a blanket `VkMemoryBarrier` not scoped to specific
   buffers
4. Begins the shadow render pass, records `executeShadow()` (see "Shadow
   mapping" above — now a `vkCmdDrawIndexedIndirect` against the
   light-frustum-culled instance set, not an unculled direct draw), ends
   it, writes timestamp 2; inserts the shadow→main image barrier (depth
   write → fragment-shader read)
5. Begins the **offscreen scene render pass** (`sceneRenderPass_`/
   `sceneFramebuffer_`, see "Dockable viewport" above), records
   `executeGraphics()`: uploads `SceneData` (light + camera + shadow
   data), pushes the grid's material constants, binds each LOD's own
   vertex/index/visible-instance buffers and issues one
   `vkCmdDrawIndexedIndirect` per LOD (3 draw calls/frame); if the
   projectile is active, pushes its own (distinct) material constants and
   issues one `vkCmdDrawIndexed` — ends the render pass; inserts a color
   barrier (color write → fragment-shader read) so ImGui can safely
   sample the result
6. Begins the **swapchain's render pass** (UI only), records
   `executeUI()` (`ImGuiPass` — dockable Viewport + debug windows) — ends
   the render pass, writes timestamp 3
7. Submits, presents

Note: the input polling, `Projectile::update()`, `updateInstanceSimulation()`
(grid collision/scatter/mutual-collision), and `updateSpin()` steps all
happen in `Application::mainLoop()` **before** `drawFrame()` is called —
see "Grid collision + scatter" above for why that world-simulation state
lives there rather than inside a `FrameRenderer` pass.

### FrameGraph

A DAG of render passes. Each `RGPass` declares:
- `name`
- `reads` — indices of passes this one depends on
- `stage` — `Compute`, `RayTracing`, `Shadow`, `Graphics`, or `UI`
- `execute` — the actual command-recording lambda

`build()` resolves execution order via Kahn's algorithm (BFS topological
sort using indegree counts), throwing on cycle detection. `executeCompute()`
/ `executeRayTracing()` / `executeShadow()` / `executeGraphics()` /
`executeUI()` walk the resolved order, filtering by stage.

### Camera

First-person controller: WASD for horizontal movement, Space/Left-Ctrl
for vertical movement along the camera's own local up axis (`getUp()`,
`cross(right(), forward())` — not world-up, though the two only diverge
once the camera pitches), mouse-look for yaw/pitch (the window is set to
`GLFW_CURSOR_DISABLED` once in `Application::init()` so the cursor is
hidden and reports an unbounded virtual position — see
`TECHNICAL_NOTES.md` §18 for why this replaced the original QE/arrow-key
scheme). Holding **Shift** reveals the cursor (`GLFW_CURSOR_NORMAL`) and
suspends mouse-look entirely, so the ImGui debug windows can actually be
clicked/dragged — GLFW's unbounded virtual cursor position in disabled
mode isn't real screen coordinates, so ImGui can't hit-test against it
otherwise (§18 addendum). Left-Ctrl was freed for the down-movement
binding above by moving the UI-reveal modifier to Shift — see §38 for
the bug this exposed in `Application.cpp`'s own independent (and, until
§38, stale) copy of this key check. `cursorVisible()` exposes this state publicly
so `Application::mainLoop()` can keep ImGui's own mouse capture in sync
with it — see "Application" above and `TECHNICAL_NOTES.md` §27 for the
inverse problem this solves (ImGui still processing the unbounded
disabled-cursor position as if it were real, and incorrectly believing
it has mouse capture). Exposes `getViewMatrix()`, called once per
frame and shared identically by both the culling compute pass (frustum
construction) and the geometry pass (vertex transform) — see
`TECHNICAL_NOTES.md` §10 for why this single-source-of-truth matters.

### ObjLoader

Loads OBJ via tinyobjloader, deduplicates vertices into a `unordered_map`
keyed by position+normal+uv (Suzanne LOD0: 2904 → 590 unique vertices as
of `suzanne_pbr.obj` - more than the original `suzanne.obj`'s 507, since
real UV/normal seams split vertices a position-only mesh didn't need to;
see `TECHNICAL_NOTES.md` §8 for that original count). Called once per
LOD mesh (`suzanne_pbr.obj` / `suzanne_lod1_uv.obj` /
`suzanne_lod2_uv.obj` — all 3 have real UV data as of Phase 23's roadmap
"Open" note; the `_uv` suffix on LOD1/LOD2 is a naming holdover from when
only LOD0 did), each returning its own `{ vertices, indices,
boundingRadius }`. Also recenters the mesh to its own bounding-box
center (raw OBJ coordinates aren't authored at local origin) and
computes `boundingRadius` — the max vertex distance from that new
center — used by `initCullingResources()` as the shared object bounding
sphere. See `TECHNICAL_NOTES.md` §16 for why recentering matters here
(per-instance rotation would otherwise orbit rather than spin in
place).

### Compute culling + LOD selection pipeline

- `ObjectBuffer` (SSBO, read-only in shader) — one shared array, 343
  entries, per-instance bounding sphere `(center.xyz, radius)`. Not
  duplicated per LOD — LOD level is a *selection* made per-frame, not a
  different object.
- `culling.comp` (the **fine** pass — see "Hierarchical / two-stage GPU
  culling" below for the coarse pass that now runs before it) — 64
  threads/workgroup:
  1. recovers this object's cluster index from its linear grid index
     (must match `VulkanContext::clusterIndexForInstance()` and
     `initSceneData()`'s generation order — see below), then reads that
     cluster's two coarse-pass visibility flags
  2. sphere-vs-6-plane test against the light's frustum, unconditional
     on camera visibility (a shadow caster can be off-screen) but now
     skipped entirely if the whole cluster already failed the coarse
     light test — passing threads claim a slot in the shared
     `ShadowVisible`/`ShadowIndirect` output pair (see "Light-frustum
     culling for the shadow pass" above)
  3. sphere-vs-6-plane frustum test against the camera, likewise skipped
     (early `return`) if the whole cluster already failed the coarse
     camera test — otherwise unchanged from the original single-LOD
     design
  4. for threads that pass the camera test, a screen-space projected-size
     check (`frustum.lodParams.x`/`.y`, runtime-tunable — see "Tunable
     LOD thresholds" below) buckets the instance into exactly one of 3
     output sets
  5. the winning bucket's thread claims a slot via `atomicAdd` on that
     bucket's own `DrawCommand.instanceCount` and writes into that
     bucket's own `VisibleLODN` buffer
- 3 parallel camera-side output pairs — `(VisibleLOD0, IndirectLOD0)`,
  `(VisibleLOD1, IndirectLOD1)`, `(VisibleLOD2, IndirectLOD2)` at
  bindings 1–6 — plus `ObjectBuffer` (0), `FrustumData` (7, camera
  frustum), `ShadowVisible`/`ShadowIndirect` (8–9), `LightFrustumData`
  (10), and the hierarchical-culling bindings (11–13, see below) — 14
  bindings total in `ComputeDescriptor`

### Hierarchical / two-stage GPU culling

Closes a previously-open roadmap item ("Multi-pass / hierarchical
culling") — see `TECHNICAL_NOTES.md` §31 for the full rationale
including a correctness proof that this can never change the final
visible set, honest at-this-scale performance framing, and the accepted
static-clustering limitation.

- The 343-instance grid is grouped into 64 clusters
  (`VulkanContext::CLUSTER_DIM=2`, `CLUSTERS_PER_AXIS=4`,
  `CLUSTER_COUNT=64`), by linear grid index, not spatial proximity.
- `cullingCoarse.comp` — a new compute shader, `local_size_x=64`,
  dispatched `(1,1,1)` (one workgroup covers all 64 clusters). One thread
  per cluster: tests that cluster's CPU-computed bounding sphere against
  both the camera and light frustums (the same `FrustumData`/
  `LightFrustumData` UBOs `culling.comp` already binds at 7/10), writing
  a direct indexed `0u`/`1u` into two new output buffers,
  `ClusterVisibleCamera`/`ClusterVisibleLight` (bindings 12/13) — no
  atomics needed, one thread owns one non-contended slot.
- `clusterBuffer_` (a `VulkanContext` member then, `culling().clusterBuffer()`
  since split step 3) — 64 cluster bounding spheres,
  recomputed and re-uploaded every frame in `updateInstanceSimulation()`
  right next to the existing `objectBuffer_` upload (center = member
  mean, radius = max member `dist(center,member)+boundingSphereRadius_`
  — an enclosing sphere that strictly contains every member sphere, the
  property the correctness proof in TECHNICAL_NOTES depends on). Same
  "recompute CPU-side, reupload the SSBO every frame" discipline
  `objectBuffer_` already established (see "Grid collision + scatter"
  below).
- `GPUCullingPass` (`FrameRenderer.cpp`) now records **two** dispatches
  instead of one: `computePipelineCoarse_` (`(1,1,1)`) then a
  `VkMemoryBarrier` (`SHADER_WRITE→SHADER_READ`,
  `COMPUTE_SHADER→COMPUTE_SHADER` — the codebase's first compute→compute
  barrier, same hand-written/blanket shape as every other barrier in
  `drawFrame()`) then `computePipeline_` (the existing fine dispatch,
  unchanged dispatch size). Both pipelines share one `ComputeDescriptor`
  set/layout — `VulkanComputePipeline::create()` gained a `shaderPath`
  parameter so a second pipeline instance could point at
  `cullingCoarse.comp.spv`.
- `clusterVisibleCameraBuffer_`/`clusterVisibleLightBuffer_` (in
  `CullingResources` since split step 3)
  — HOST_VISIBLE like every other compute SSBO here, downloaded each
  frame in `FrameRenderer::drawFrame()` at the same safe post-fence-wait
  point the LOD visible counts already use, summed, and shown as
  "Clusters visible (camera/light): N / 64" in the "GPU Culling Stats"
  ImGui window.

### Tunable LOD thresholds (Phase 12, screen-space since Phase 14)

`culling.comp`'s LOD1/LOD2 cutoffs used to be `const float` shader
constants (Phase 12 made them runtime-tunable `FrustumPlanes` data
instead — see `TECHNICAL_NOTES.md` §26 — but still a flat world-space
distance pair); Phase 14 (`TECHNICAL_NOTES.md` §32) changed what that
data *means*, from a raw distance to a screen-space projected size in
pixels, without reintroducing a shader constant.

`FrustumPlanes` (`include/vulkan/culling/Frustum.h`) carries a 4th
field, `lodParams`: `x` = LOD1 screen-size threshold (px), `y` = LOD2
screen-size threshold (px), `z` = the frame's screen projection scale
(`sceneHeightPx / (2*tan(fovY/2))`, derived every frame in
`GPUCullingPass` from `Camera::FOV_DEGREES` — the same vertical FOV
`Camera::getProjectionMatrix()` itself uses — and the scene render
target's *current* height, `sceneColorTarget().extent().height`, which
follows the Viewport size since Phase 16), `w` unused. `culling.comp` derives each object's approximate
on-screen size as `radius * lodParams.z / camDist` (small-angle
approximation) and compares that against `lodParams.x`/`.y`, instead of
comparing raw distance against a flat threshold — so the same threshold
means the same apparent size regardless of camera FOV or output
resolution, where a flat world-unit distance didn't.
`RenderSettings::lod1ScreenSize()`/`lod2ScreenSize()`/setters keep
`lod1ScreenSize_ >= lod2ScreenSize_` (the inverse of the old distance
invariant — screen size shrinks with distance, so LOD1's threshold, the
closer/bigger boundary, must stay the larger pixel value). Two sliders
in the "GPU Culling Stats" ImGui window (next to the LOD0/1/2 visible
counts they control) drive it live, no shader recompile.

- Each `IndirectDrawBuffer.instanceCount` is reset to 0 by the CPU each
  frame before dispatch, exactly as in the single-LOD design — the
  reset now happens 3 times (once per LOD) instead of once
- `vkCmdDrawIndexedIndirect` — called once per LOD mesh (3 draw calls
  total per frame), each bound to that LOD's own vertex/index/visible-
  instance buffers; the CPU never reads back which instances passed
  culling, which LOD bucket they landed in, or how many during the
  frame that produced them — it only reads the resulting counts *after*
  the frame, for the debug overlay (§11)

**Mesh-detail-derived LOD2 default (Phase 18)** — closes the roadmap's
last LOD gap: `lod1ScreenSize_`/`lod2ScreenSize_` were two *independent*
hand-picked constants (120px/60px), with nothing tying either to how
detailed the LOD1/LOD2 meshes actually are relative to each other. See
`TECHNICAL_NOTES.md` §40 for the full rationale.
- `VulkanContext::initSceneData()` captures each LOD's triangle count
  (`mesh.indices.size() / 3`) right after that LOD's own `ObjLoader::
  load()` call, into `lod0TriangleCount_`/`lod1TriangleCount_`/
  `lod2TriangleCount_`.
- `lod2DetailRatio()` = `lod2TriangleCount_ / lod1TriangleCount_` — how
  much simpler LOD2 is than LOD1. `lod2ScreenSize_`'s *startup default*
  becomes `lod1ScreenSize_ * lod2DetailRatio()` instead of an
  independent literal — a bigger detail drop between LOD1 and LOD2
  pushes the LOD1→LOD2 switch to a smaller screen size (further away/
  smaller on screen), delaying the more jarring pop until it's less
  perceptible. `lod1ScreenSize_` itself is unchanged — still the one
  manually-anchored top-level threshold, since there's no "LOD -1" mesh
  to derive it from.
- The "GPU Culling Stats" ImGui window shows the three triangle counts
  and the ratio, plus a "Reset LOD2 to mesh-derived default" button
  (`resetLod2ScreenSizeToMeshDefault()`) so a manually-dragged
  `LOD2 Screen Size` slider value can always be recovered. The sliders
  themselves are unchanged — this only changes what value they start at
  and offer as a reset target, not the runtime tuning mechanism.
- No `culling.comp`/`ComputeDescriptor`/`FrustumPlanes` changes — purely
  a CPU-side default-derivation and ImGui-display change; the shader
  still just reads whatever's in `lodParams.x`/`.y`.

### Transparency: alpha blending + GPU sort (Phase 21)

Lays the groundwork for planned future translucent materials (jelly,
glass, liquid). See `docs/TECHNICAL_NOTES.md` §43 for the full
rationale, including why sorting (not OIT) and why odd-even
transposition (not bitonic).

- `culling.comp` writes camera distance (already computed for the LOD
  test) into each compacted instance's `position.w` — previously an
  unused `1.0`, since `triangle.vert` only ever reads `.xyz`.
- `sortInstances.comp` (new) — originally dispatched `(3,1,1)`, one
  workgroup per LOD bucket (`gl_WorkGroupID.x` selects which); grew to
  `(6,1,1)` in Phase 23 M2 once a second ("special") set of buckets
  existed to sort too (see "Transparency shading model completion" below).
  Loads a bucket into shared memory, runs a parallel odd-even
  transposition sort descending by that distance, writes it back in
  place. Originally shared `computeDescriptor_`'s existing bindings 1-6
  (`VisibleLODN`/`IndirectLODN`) with no new buffers; M2 added bindings
  14-19 for the special set. `sortPipeline_` (`CullingResources` since split step 3) shares
  `computePipelineCoarse_`'s `shaderPath`-parameter pattern.
- `GPUCullingPass` (`FrameRenderer.cpp`) dispatches this after the fine
  culling pass, behind one more compute→compute `VkMemoryBarrier` (same
  shape as the coarse→fine one) — only when
  `transparencySortEnabled() && isTransparent()`, a zero-cost no-op
  otherwise.
- `GeometryPass` draws LOD buckets `2,1,0` (farthest-to-nearest) instead
  of `0,1,2` once transparent — provably correct macro-ordering between
  buckets already, since `lod1ScreenSize_ >= lod2ScreenSize_` means
  LOD0's camera-distance range is strictly less than LOD1's, which is
  strictly less than LOD2's. The sort only needs to fix ordering
  *within* a bucket.
- `VulkanContext::transparentPipeline_` — a sibling of `pipeline_`
  (`VulkanPipeline::create()`'s new `transparent` parameter: blend on,
  depth-write off, depth-test still on), since this codebase bakes
  pipeline state at creation with no dynamic-blend precedent.
  `resizeSceneTarget()` recreates it alongside `pipeline_`/
  `skyboxPipeline_` for the same reason all three target
  `sceneColorTarget_`'s extent.
- `gridAlpha()` (default `1.0`) selects which pipeline `GeometryPass`
  binds and feeds `MaterialPushConstants::albedo.a`, which
  `triangle.frag` now outputs directly instead of a hardcoded `1.0`.
- Out of scope in Phase 21 itself: the actual jelly/glass/liquid shading
  model, mixed opaque+transparent instances, and the projectile's blend
  order relative to the grid. **All three closed in Phase 23** — see
  the "Transparency shading model completion" section immediately below.

### Master texture toggle (Phase 22)

See `docs/TECHNICAL_NOTES.md` §44. `MaterialPushConstants::
metallicRoughness.z` (previously unused) is `1.0`/`0.0` for use-textures/
flat-shading, set from `RenderSettings::texturesEnabled()` (default
**false**) when the grid's and projectile's push constants are built
each frame. `triangle.frag` branches on it — since it's a push constant,
identical for every fragment in a draw, branching around the `texSampler`/
`normalMap`/`metallicRoughnessMap`/`aoMap` samples is uniform control
flow, not per-fragment divergence. Off reproduces Phase 8 milestone 1's
flat, push-constant-only PBR shading (still real lighting/shadows/IBL);
on is Phase 20's real brick material, unchanged. A new "Material"
section in the "GPU Culling Stats" ImGui window exposes it as an
"Enable Textures" checkbox.

### Transparency shading model completion (Phase 23)

Closes all three gaps Phase 21 explicitly left open. See
`docs/TECHNICAL_NOTES.md` §45-§47 for the full designs; docs/planning/roadmap.md's
Phase 23 entry has the milestone-by-milestone summary.

- **M1 — Refraction/IOR (§45).** Global toggle
  (`RenderSettings::refractionEnabled()`/`refractionIOR()`), takes
  priority over `gridAlpha()` when both are set. Instead of splitting
  `GeometryPass` into two render passes for a same-frame background
  capture, a new `sceneColorCopy_` is `vkCmdCopyImage`'d from the
  *previous* frame's fully-composited `sceneColorTarget_` once per frame
  (before this frame's scene pass begins) - one frame of temporal lag,
  no `FrameGraph` structural change. New `refractivePipeline_` (opaque
  depth behavior, not `transparentPipeline_`'s - refraction composites
  in-shader) with its own 3rd descriptor set (`refractionDescriptor_`,
  reusing `CubeSamplerDescriptor`'s shape for a flat 2D sampler) and its
  own fragment shader (`triangle_refractive.frag`, a deliberate fork of
  `triangle.frag` - a shared shader would force the 3rd set onto
  pipelines that never bind it). IOR reuses
  `MaterialPushConstants.metallicRoughness.w`; `SceneData.shadowParams.y/z`
  carry the scene target's pixel size for screen-UV recovery.
- **M2 — Mixed opaque + special-material instances (§46).** Every
  `materialStride()`'th grid instance (`mixedMaterialsEnabled()`, default
  off) uses whichever material M1's toggles select, while the rest stay
  on the always-opaque `pipeline_`. Real GPU-side bucketing (not a
  `discard` shortcut - see §46 for why): `ObjectData` gained
  `materialFlags.x`, `culling.comp` compacts each LOD tier into one of
  *two* buffer pairs instead of one (`ComputeDescriptor` 14→20 bindings),
  and `GeometryPass`'s per-bucket bind/push/draw sequence was factored
  into a `drawGridBucket` lambda, called once (normal bucket) or twice
  (normal + special) depending on the toggle.
- **M3 — Projectile draw-order interleaving (§47).** Only engages when
  `transparent && projectile.isActive()` - opaque/refractive occlusion is
  depth-test-only and keeps the projectile's original "always last"
  position. Reuses `culling.comp`'s own screen-size-to-distance formula
  to convert the LOD1/LOD2 screen-size thresholds back into equivalent
  camera distances, compares the projectile's actual distance against
  those, and splices its draw (`drawProjectile`, extracted from the old
  inline block) between two partial `drawGridBucket` calls
  (`stepFrom`/`stepTo` parameters) at one of 3 coarse insertion points -
  bucket-level placement, not an exact per-instance sort merge.

---

### Ray tracing (Phase 24: infrastructure + RT Debug view; Phase 25: RT shadows; Phase 26: one-bounce GI)

First step of the ray-traced GI direction (`docs/planning/roadmap.md`, "Next
direction"; design in
`docs/superpowers/specs/2026-12-04-ray-tracing-gi-design.md`). Phase 24
builds the plumbing and a debug view; Phase 25 adds ray-traced hard
shadows as a runtime alternative to the shadow map; Phase 26 adds
one-bounce ray-traced diffuse GI as a runtime alternative to the
irradiance cubemap, plus an optional ground plane.

- **Device selection** (`VulkanDevice`): physical devices are scored
  (discrete +1000, full RT support +500) instead of taking the first
  suitable one. With RT, `VK_KHR_acceleration_structure` /
  `VK_KHR_ray_tracing_pipeline` / `VK_KHR_deferred_host_operations` plus
  `bufferDeviceAddress` are enabled through a `VkPhysicalDeviceFeatures2`
  chain, and the KHR entry points are loaded into `RayTracingFunctions`
  (`VulkanDevice::rt()`). `rayTracingSupported()` gates every RT object.
  `RENDERER_DISABLE_RT=1` forces the non-RT path for fallback testing.
- **Buffers**: `VulkanBuffer::create()` chains
  `VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT` whenever the usage includes
  `SHADER_DEVICE_ADDRESS`; `deviceAddress()` returns it. Vertex/index
  buffers take an `extraUsage` (AS build input + device address +
  storage) only on the RT path.
- **Acceleration structures** (`VulkanAccelerationStructure.h`): one
  `VulkanBlas` per LOD mesh, built once in `initSceneData()`. `VulkanTlas`
  holds a TLAS + persistently mapped instance buffer + scratch buffer
  **per frame-in-flight slot** (`kSlots = 2`), sized for
  `OBJECT_COUNT + 2` (projectile + ground plane), fully rebuilt every
  frame (`PREFER_FAST_BUILD`).
  `VulkanContext::buildRtInstances()` produces the instance list from the
  same CPU state that feeds `objectBuffer_`: every grid instance uses
  **LOD0's** BLAS with `translate(scene_.positions()[i]) *
  rotateY(scene_.spinAngle())`; the projectile (while active) uses LOD2's BLAS;
  the ground plane (while enabled, Phase 26) uses its own BLAS with
  `translate(0, kGroundY, 0)`. `instanceCustomIndex` bits 0–15 = object
  index (grid 0..342, projectile `OBJECT_COUNT` = 343, ground plane 344),
  bits 16–17 = geometry-table entry (Phase 25), which Phase 26 also uses
  as the material slot (0 grid, 2 projectile, 3 ground plane).
- **Pipeline** (`VulkanRayTracingPipeline`): one raygen, N miss shaders,
  one closest-hit group, with an SBT (each record padded to
  `shaderGroupBaseAlignment`; the miss region is N records at that
  stride). Set 0 is `RayTracingDescriptor` (binding 0 TLAS, binding 1
  RT storage image, binding 2 geometry table, Phase 26: binding 3 GI
  storage image, 4 environment cubemap, 5 irradiance cubemap), one set
  per frame slot, written by `RayTracingResources::writeDescriptors()`
  (via `VulkanContext::writeRtDescriptors()`) from
  an `RtDescriptorResources` struct. The push range is RAYGEN-only and
  sized per pipeline: `RtCameraPush {invView, invProj}` (128 B, RT
  Debug), `RtShadowPush {invView, invProj, lightDir}` (144 B, RT
  shadows) or `RtGiPush` (192 B, RT GI: + sun radiance, ground albedo,
  frame index, rays per pixel).
- **Geometry table** (`RayTracingResources::geometryTable_`, Phase 25): `kRtGeometryEntries`
  (4) × `RtGeometryEntry {vertexAddr, indexAddr}` — one per LOD, plus the
  ground plane (Phase 26) — HOST_VISIBLE | HOST_COHERENT, written once. Closest-hit picks the entry by the LOD in
  `instanceCustomIndex` and reads triangle vertices through
  `GL_EXT_buffer_reference` (addresses as `uvec2`, so no `shaderInt64`).
- **Output** (`VulkanRtImage`): RGBA16F, always sized to
  `sceneColorTarget_` (recreated in `resizeSceneTarget()`). Since Phase
  25 it is created **unconditionally** in `initEnvironment()` — even
  without RT — because it is also `IBLDescriptor`'s set 1 binding 3
  (`rtShadowImage` in `pbr.glsl`), which every lit fragment shader binds.
  `resizeSceneTarget()` recreates it and rewrites that binding. Created
  cleared and in `SHADER_READ_ONLY_OPTIMAL`, so it's valid to sample even
  on frames where the RT pass doesn't run. Phase 26's GI image
  (`rt().giImage()`)
  follows the same rules as IBL set binding 4 (`rtGiImage` in
  `pbr.glsl`); `IBLDescriptor::updateRtImages()` rewrites both bindings
  on resize.
- **Frame**: `FrameRenderer::recordRayTracingPass()` runs between
  Compute and Shadow: TLAS build → AS barrier → image to `GENERAL` →
  `RayTracingPass` (bind, push, `vkCmdTraceRaysKHR`) → image back to
  `SHADER_READ_ONLY_OPTIMAL`. It records nothing unless `rt().ready() &&
  (rtDebugEnabled() || rtShadowsActive() || rtGiActive())` (all default
  off), so by default rendering is unchanged. With RT shadows active the
  shadow pipeline writes the RT image (it takes precedence over RT
  Debug). With RT GI active, the GI pipeline additionally traces into the
  GI image (disjoint images, no barrier between the two traces), and the
  GI image joins the RT image's layout transitions.
- **RT shadows** (Phase 25, `shaders/rtShadow*.r*`): raygen traces a
  primary ray (closest-hit returns hit distance, world-space smooth
  normal and a shadow-terminator-corrected origin; miss 0 returns
  t = −1), then one hard shadow ray toward
  `-lightDir` (`TERMINATE_ON_FIRST_HIT | SKIP_CLOSEST_HIT`, miss 1 marks
  it lit). Image: R = visibility (1 lit / 0 occluded), G = primary hit
  distance. `SceneData.shadowParams.w = 1` tells `pbr.glsl`'s
  `sceneShadow()` to `texelFetch` it at `gl_FragCoord` and use R only
  where G agrees with the fragment's own camera distance (tolerance
  `0.02·d + 0.05`); otherwise — LOD1/LOD2 silhouettes the LOD0 TLAS
  doesn't match, sky pixels — it falls back to `calcShadow()`. Created
  only when `maxPushConstantsSize >= 144` (`rt().shadowsAvailable()`).
- **RT GI** (Phase 26, `shaders/rtGI.rgen` + the RT-shadow closest-hit
  and miss shaders): primary ray as above, then N cosine-weighted bounce
  rays (`rtGiRaysPerPixel()`, 1–16, default 4). Miss → environment
  cubemap; hit → `albedo_slot · (sun · NdotL · shadow-ray visibility / π
  + irradianceMap(n))`. Image: rgb = mean (same convention as
  `irradianceMap`), a = primary hit distance. `SceneData.lightDirection.w
  = 1` tells `pbr.glsl`'s `sceneIrradiance()` to use it where
  `rtDistanceAgrees()` (the shared test `sceneShadow()` also uses), and
  the irradiance cubemap elsewhere. Created only when
  `maxPushConstantsSize >= 192` (`rt().giAvailable()`). Since Phase 27
  `rtGI.rgen` writes into `GiDenoiser`'s images, not into the GI image
  directly; see the next bullet.
- **RT GI denoiser** (Phase 27, §53, `GiDenoiser` in
  `vulkan/raytracing/`, owned by `RayTracingResources`, RT only).
  `rtGI.rgen` writes:
  - `raw` (RT binding 3);
  - `surface`: oct normal, t, instance id (binding 7);
  - `motion`: previous pixel and distance (binding 8). It is computed
    from the hit's object-space point and last frame's per-instance
    transforms in `RtMotionData` (binding 6, one HOST_COHERENT buffer
    per frame slot, filled by `FrameRenderer::updateGiDenoiseInputs()`,
    which also decides history resets).

  Right after the trace, still inside `recordRayTracingPass()`,
  `GiDenoiser::record()` runs these compute passes:
  - `giTemporal.comp`: reprojection, history ≤ 32, moments, variance;
  - `giAtrous.comp` × 1–5: steps 1–16; iteration 0 also writes this
    frame's history half;
  - `giResolve.comp`: writes the GI image (IBL binding 4) with the
    Phase 26 contract.

  With Denoise off, only the resolve runs (a raw copy). History,
  moments and the surface copy alternate by `frameCounter_ & 1`, not by
  frame slot. Every denoise image is a GENERAL storage image at the
  scene-target size, recreated with it. The GI image's final transition
  to `SHADER_READ_ONLY` now waits on the COMPUTE stage.
- **Ground plane** (Phase 26, `GroundPlane`): static quad at y = −11,
  own vertex/index/instance buffers, UBO + descriptor (projectile
  pattern) and BLAS. Drawn in GeometryPass with the opaque `pipeline_`
  right after the skybox when `groundPlaneEnabled()` (default off); not
  culled, not drawn into the shadow map.
- **UI**: "Lighting" window "Shadows" combo (Shadow map / Ray traced;
  greyed out with a reason when RT shadows are unavailable). While RT
  shadows are active it also shows "Show shadow-map fallback (magenta)"
  (`shadowParams.w = 2`, `pbr.glsl applyRtShadowDebug()`) and a note
  under "Shadow Bias". Phase 26 adds an "Indirect diffuse" combo (IBL
  irradiance / Ray traced (1 bounce)), with "GI rays/pixel" and "Show GI
  fallback (cyan)" (`lightDirection.w = 2`) while active, and a "Ground
  plane" checkbox with a "Ground albedo" picker. Phase 27 adds
  "Denoise", "Denoise view" (Final / Temporal only / Raw / History length
  / Variance; the two heatmaps go to `GiDenoiser::debugImage()`, shown
  in the RT Debug window only), "A-trous iterations" and "Reset history"
  under the GI controls. "RT Debug"
  window (docked with the other debug tabs) — toggle, TLAS instance
  count, and the RT image at the Viewport's aspect ratio. Debug shaders
  (`shaders/rtDebug.*`) color each instance by a hash of the object index
  (`gl_InstanceCustomIndexEXT & 0xFFFF`), projectile white; with RT
  shadows on it shows the shadow buffer instead (captioned); with RT GI
  on it also shows the GI buffer (raw HDR rgb) underneath; the ground
  plane is flat grey.

See `TECHNICAL_NOTES.md` §48 (infrastructure), §49 (RT shadows) and §50
(RT GI + ground plane) for
the reasoning behind these choices.

## Current Dependency Graph

```
Application
└── VulkanContext
    ├── VulkanInstance
    ├── VulkanSurface
    ├── VulkanDevice
    ├── VulkanSwapchain
    ├── VulkanDepthBuffer
    ├── VulkanRenderPass
    ├── VulkanPipeline (graphics)
    ├── shadow_ : ShadowResources { VulkanShadowMap / VulkanRenderPass (depth-only) /
    │     VulkanFramebuffer (depth-only) / VulkanShadowPipeline } (see "Shadow
    │     mapping" module notes)
    ├── VulkanSceneColorTarget / VulkanDepthBuffer (sceneColorDepth_) /
    │     VulkanRenderPass (offscreen-color) / VulkanFramebuffer - the
    │     offscreen scene target GeometryPass now renders into, sampled by
    │     ImGui's "Viewport" window (see "Dockable viewport" module notes)
    ├── VulkanDescriptor (graphics, 7 bindings: UBO / albedo / SceneData /
    │     shadow map / normal / metallic-roughness / AO combined-image-samplers)
    ├── culling_ : CullingResources { ComputeDescriptor + computePipeline_ (fine) /
    │     computePipelineCoarse_ / sortPipeline_ sharing it, ObjectBuffer /
    │     FrustumBuffer, and the shadow-pass and cluster buffers listed below }
    │     ComputeDescriptor (compute, 20 bindings: object / 3×visible / 3×indirect /
    │     camera frustum / shadow-visible / shadow-indirect / light frustum /
    │     cluster bounds / cluster-visible-camera / cluster-visible-light /
    │     3×visible-special / 3×indirect-special — the last 6, bindings
    │     14-19, are Phase 23 M2's "special"-material sibling buckets)
    ├── lods_[3] : LODMesh { VertexBuffer, IndexBuffer, VisibleInstanceBuffer,
    │     IndirectDrawBuffer, VisibleInstanceBufferSpecial, IndirectDrawBufferSpecial }
    │     (the last two, Phase 23 M2, are empty/unused unless mixedMaterialsEnabled())
    ├── transparentPipeline_ / refractivePipeline_ (Phase 21/23 M1 - alpha-blend
    │     and refractive siblings of pipeline_, see "Transparency" sections above)
    ├── sceneColorCopy_ / refractionDescriptor_ (Phase 23 M1 - previous-frame
    │     scene capture + its sampler descriptor, see §45)
    ├── culling_: ObjectBuffer (shared, 343 entries, re-uploaded every frame) / FrustumBuffer
    ├── culling_: shadowVisibleInstanceBuffer_ / shadowIndirectDrawBuffer_ / lightFrustumBuffer_
    │     (shadow pass's light-frustum-culled instance set, same shape as a
    │      single LOD's {VisibleInstanceBuffer, IndirectDrawBuffer} - see
    │      "Light-frustum culling for the shadow pass" module notes)
    ├── rt_ : RayTracingResources (split step 4, §51) {
    │     blas_[3] / tlas_ / descriptor_ / debugPipeline_ / shadowPipeline_ /
    │     giPipeline_ / geometryTable_ (Phase 24/25/26 - only created when
    │     VulkanDevice::rayTracingSupported(); see "Ray tracing" module notes)
    │     image_ / giImage_ (RT output + RT GI images - created
    │     unconditionally since Phase 25/26, because they are also
    │     ibl_.descriptor()'s set 1 bindings 3/4) }
    ├── groundPlane_ (Phase 26 - optional floor: own mesh/instance buffer,
    │     UBO+descriptor, BLAS with RT; see "Ray tracing" module notes)
    ├── culling_: computePipelineCoarse_ / clusterBuffer_ / clusterVisibleCameraBuffer_ /
    │     clusterVisibleLightBuffer_ (hierarchical culling's coarse pass -
    │     64 clusters, re-uploaded every frame like ObjectBuffer - see
    │     "Hierarchical / two-stage GPU culling" module notes)
    ├── scene_ (SceneSimulation: rest formation / live positions /
    │     velocities, all 343 entries, spin, collision params, deltaTime
    │     clamp, Projectile — see "Grid collision + scatter" module notes)
    ├── Material (material_ - bundles 4 VulkanTexture: albedo/normal/
    │     metallic-roughness/AO, see "Lighting" module notes)
    ├── ibl_ : IblResources { environmentCubemap_ / skyboxDescriptor_ /
    │     irradianceCubemap_ / prefilteredCubemap_ / brdfLut_ / iblDescriptor_ }
    │     (split step 3, §51); the IBL milestones below
    ├── ibl_: environmentCubemap_ / skyboxDescriptor_, + skyboxPipeline_ (own
    │     member, viewport-baked) (IBL
    │     Milestone 1 - baked-once procedural sky cubemap + the live
    │     skybox draw that samples it, see "Image-Based Lighting" module
    │     notes)
    ├── ibl_: irradianceCubemap_ (IBL Milestone 2 - baked-once diffuse
    │     irradiance cubemap, see "Image-Based Lighting" module notes)
    ├── ibl_: prefilteredCubemap_ / brdfLut_ / iblDescriptor_ (IBL Milestone 3 -
    │     baked-once specular-prefiltered mip-chain cubemap + BRDF LUT,
    │     bundled with irradianceCubemap_ into iblDescriptor_ bound as
    │     pipeline_'s set 1 - IBL is now complete; Phase 25 added binding 3,
    │     rt_.image(), for RT shadows; Phase 26 binding 4, rt_.giImage(), for RT GI)
    ├── sceneDataBuffer_ (shared UBO: light direction/color/intensity, camera pos,
    │     lightViewProj, shadow bias — bound at binding 2 on both descriptor_ and
    │     projectileDescriptor_, now also read by the vertex stage)
    ├── projectileUniformBuffer_ / projectileDescriptor_ / projectileInstanceBuffer_
    │     (own UBO+descriptor+1-entry instance buffer — reuses lods_[2]'s mesh)
    └── Camera
        └── FrameRenderer
            └── FrameGraph
                ├── GPUCullingPass (Compute) — coarse per-cluster frustum
                │                    test (both camera and light), then
                │                    fine camera frustum test + LOD
                │                    fan-out, plus an independent light-
                │                    frustum test compacting shadow casters,
                │                    both fine tests gated on the coarse
                │                    pass's per-cluster flags
                ├── ShadowPass (Shadow) — depth-only, draws the light-
                │                          frustum-culled instance set via
                │                          vkCmdDrawIndexedIndirect
                ├── GeometryPass (Graphics, reads CullingPass + ShadowPass,
                │   │                       renders into sceneFramebuffer_) —
                │   │                       1× vkCmdDraw (skybox, drawn
                │   │                       first, depth test/write off) +
                │   │                       per-draw push constant
                │   │                       (MaterialPushConstants: albedo/metallic/roughness)
                │   │                       + 3× vkCmdDrawIndexedIndirect (up to
                │   │                       6× once Phase 23 M2's mixed-materials
                │   │                       special bucket is active)
                │   │                       + 1× vkCmdDrawIndexed (projectile, if
                │   │                       active - possibly spliced mid-sequence
                │   │                       rather than last, see Phase 23 M3/§47)
                └── ImGuiPass (UI, reads GeometryPass, runs in the
                                              swapchain's own render pass) —
                                              dockable "Viewport" window
                                              (samples sceneColorTarget_) +
                                              debug windows (see "Dockable
                                              viewport" module notes)
```

> **Resolved:** `VulkanContext::instanceBuffer_` (the original static,
> CPU-uploaded-once instance buffer from the pre-culling design) used to
> be dead weight here — created/destroyed but never bound anywhere,
> since every LOD's `visibleInstanceBuffer` is what actually gets bound
> at binding 1. It and the now-orphaned `InstanceBuffer` class have
> since been deleted entirely (same cleanup pass that removed
> `RGPass::pipeline`). Kept as a historical note, same category as the
> `visibilityBuffer_` find in §12.

---

## Frame pipeline (as implemented)

```
Application::mainLoop()  (before FrameRenderer::drawFrame() is even called)
        │
glfwPollEvents() → if framebuffer is 0×0 (minimized), glfwWaitEvents()
                   in a loop instead of calling drawFrame() at all
                   (Phase 17, TECHNICAL_NOTES §39)
        │
Poll input: WASD/Space/Ctrl/mouse-look, click (fire projectile), R (reset
            grid), T (toggle spin), Shift (reveal cursor for ImGui), Esc (quit)
        │
scene().projectile().update(dt)     — flight, lifetime expiry
        │
VulkanContext::updateInstanceSimulation(dt)
   ├─ scene_.update(dt) (SceneSimulation, CPU only):
   │    ├─ integrate velocity + damping into the live positions
   │    ├─ projectile-vs-grid blast check (one explosion per flight)
   │    └─ mutual instance-vs-instance overlap pushout (O(n²), every frame)
   └─ re-upload culling_.objectBuffer() / clusterBuffer() from scene_.positions()
        │
scene().updateSpin(dt)              — accumulated angle, skipped if paused
        │
════════ FrameRenderer::drawFrame() ════════
        │
Check for a needed swapchain resize (window-size mismatch, or a
suboptimal/out-of-date flag from the previous frame's acquire/present) →
VulkanContext::resizeSwapchain() + FrameRenderer::recreateSwapchainResources()
if so (Phase 17, TECHNICAL_NOTES §39) — also apply any scene-target
resize queued by the previous frame's ImGuiPass (Phase 16, TECHNICAL_NOTES §36)
        │
Wait Fence → Read back previous frame's 3 LOD instance counts + coarse-
pass cluster-visible counts (debug overlay) + this frame slot's 5 GPU
timestamps → Culling/Ray Tracing/Shadow/Graphics/Total ms (if the GPU
supports timestamp queries — see TECHNICAL_NOTES §23)
        │
Acquire Swapchain Image (VK_ERROR_OUT_OF_DATE_KHR → recreate + return
                          without submitting, retried next drawFrame() call)
        │
Reset IndirectLOD0/1/2.instanceCount = 0            (3× CPU write)
Reset IndirectLOD0/1/2Special.instanceCount = 0     (3× CPU write, Phase 23 M2 -
   always reset regardless of mixedMaterialsEnabled(), stays at 0 if unused)
Reset ShadowIndirect.instanceCount = 0              (CPU write, indexed by LOD0)
   [FrameRenderer::readbackFrameStats() runs just before this, reading back
   the *previous* use of this frame slot's LOD/cluster/GPU-timing stats -
   see "FrameRenderer::drawFrame() split" below]
        │
Reset this frame's VkQueryPool → write timestamp 0 (TOP_OF_PIPE)
        │
Compute: GPUCullingPass (see TECHNICAL_NOTES §31) — FrameRenderer::recordComputePass()
   (upload camera frustum + light frustum (zeroToOne=true, see
    TECHNICAL_NOTES §28) →
    [3a] Coarse dispatch (1,1,1), 64 threads = 64 clusters: sphere test
    each cluster's bounding sphere (clusterBuffer_, re-uploaded every
    frame from instanceCurrentPositions_) vs. both frustums, write
    ClusterVisibleCamera/ClusterVisibleLight flags →
    compute→compute VkMemoryBarrier (SHADER_WRITE→SHADER_READ) →
    [3b] Fine dispatch (OBJECT_COUNT+63)/64, 343 threads: each thread
    reads its cluster's flags first and skips the corresponding plane
    test entirely if that cluster was coarse-rejected, otherwise same as
    before - light-frustum survivors compact into ShadowVisible/
    ShadowIndirect unconditionally; camera-frustum survivors additionally
    get distance-based LOD bucketing, atomic-compacted into the normal or
    special buffer pair per LOD depending on materialFlags.x (Phase 23 M2,
    §46) →
    [3c] if transparencySortEnabled() && isTransparent(): compute→compute
    VkMemoryBarrier, then sortInstances.comp dispatch (6,1,1) - one
    workgroup per bucket (3 normal + 3 special, Phase 23 M2), odd-even
    transposition sort descending by camera distance for correct
    back-to-front alpha-blend order; skipped entirely otherwise, a
    zero-cost no-op)
        │
Write timestamp 1 (BOTTOM_OF_PIPE) — closes the Culling interval
        │
Memory Barrier (SHADER_WRITE → VERTEX_ATTRIBUTE_READ | INDIRECT_COMMAND_READ)
        │
if rt().ready() && (rtDebugEnabled() || rtShadowsActive() || rtGiActive()):
   recordRayTracingPass() (Phase 24/25/26) —
   VulkanTlas::recordBuild(slot, buildRtInstances()) → barrier
   (AS_BUILD write → RAY_TRACING_SHADER read) → RT image UNDEFINED →
   GENERAL → RayTracingPass: bind RT pipeline (shadow pipeline if RT
   shadows are active, else RT Debug) + slot's set, push {invView,
   invProj[, lightDir]}, vkCmdTraceRaysKHR → RT image → SHADER_READ_ONLY
   (dst FRAGMENT_SHADER: GeometryPass's sceneShadow() reads it).
   Phase 26 - with RT GI active, the GI pipeline also traces into the
   GI image (same transitions; sceneIrradiance() reads it)
        │
Write timestamp 2 (BOTTOM_OF_PIPE) — closes the Ray Tracing interval
        │
Begin Shadow Render Pass (own framebuffer, fixed 2048×2048 resolution)
        │
Shadow: ShadowPass — FrameRenderer::recordShadowPass()
   push {lightViewProj, spin rotation} → bind LOD0 vertex/index buffers +
   shadowVisibleInstanceBuffer_ → vkCmdDrawIndexedIndirect against
   shadowIndirectDrawBuffer_ (GPU-supplied instance count) → if
   projectile active: push {lightViewProj, identity}, bind LOD2 mesh +
   its instance buffer, vkCmdDrawIndexed (unculled - single instance)
        │
End Shadow Render Pass
        │
Write timestamp 3 (BOTTOM_OF_PIPE) — closes the Shadow interval
        │
Image Memory Barrier (LATE_FRAGMENT_TESTS write → FRAGMENT_SHADER read)
        │
if refractionEnabled() && sceneColorEverRendered(): recordRefractionCopy()
   (Phase 23 M1, §45) — barrier sceneColorTarget_ to TRANSFER_SRC_OPTIMAL +
   sceneColorCopy_ to TRANSFER_DST_OPTIMAL → vkCmdCopyImage (previous
   frame's fully-composited scene → sceneColorCopy_) → barrier
   sceneColorCopy_ to SHADER_READ_ONLY_OPTIMAL. Skipped outright when
   refraction is off, or on the one frame right after init/resize.
        │
Begin Offscreen Scene Render Pass (sceneRenderPass_/sceneFramebuffer_,
   live-resized to the docked Viewport panel's size - see "Live-resized
   viewport target" module notes)
        │
Graphics: GeometryPass — FrameRenderer::recordScenePass()
   upload SceneData (light + camera + lightViewProj + shadow bias +
   sceneColorTarget_'s pixel size, Phase 23 M1) →
   draw skybox (fullscreen triangle, samples environmentCubemap_, depth
   test/write off - drawn first so the grid naturally overdraws it,
   see "Image-Based Lighting" module notes) →
   pick activePipeline (refractivePipeline_ if refractionEnabled(), else
   transparentPipeline_ if isTransparent(), else pipeline_) and
   normalPipeline (pipeline_ if mixedMaterialsEnabled(), else
   activePipeline) →
   draw the *normal* bucket via drawGridBucket (bind normalPipeline, set 1
   iblDescriptor_, set 0 descriptor_, set 2 refractionDescriptor_ if
   applicable, push grid material constants, then one
   vkCmdDrawIndexedIndirect per LOD against the normal VisibleLODN/
   IndirectLODN pair) →
   if mixedMaterialsEnabled() (Phase 23 M2, §46): draw the *special*
   bucket the same way via drawGridBucket, but against the
   VisibleLODNSpecial/IndirectLODNSpecial pair and activePipeline →
   if the projectile is active and something is alpha-blended
   (transparent, Phase 23 M3, §47): drawBucketWithInterleavedProjectile
   splits whichever bucket is alpha-blended into two partial
   drawGridBucket calls (LOD steps [0,k) and [k,3)) around the
   projectile's own draw, k chosen by comparing the projectile's camera
   distance against the LOD1/LOD2 screen-size thresholds converted back
   to equivalent distances (Frustum.h's screenProjectionScale()) -
   otherwise the projectile draws once, after everything, unchanged from
   pre-M3 (bind set 0 projectileDescriptor_, push its own material
   constants, bind LOD2 mesh + its instance buffer, vkCmdDrawIndexed)
        │
End Offscreen Scene Render Pass
        │
Image Memory Barrier (COLOR_ATTACHMENT_OUTPUT write → FRAGMENT_SHADER read)
        │
Begin Swapchain Render Pass (renderPass_/framebuffer_ - UI only, no 3D
   geometry draws here anymore)
        │
UI: ImGuiPass — FrameRenderer::recordUIPass() runs the ImGuiPass lambda,
   which calls DebugPanels::draw() — DockSpaceOverViewport +
   dockable "Viewport" window (ImGui::Image samples sceneColorTarget_) +
   stats overlay + live lighting/shadow sliders + shadow map debug
   preview + Transparency section (Grid Alpha / Refraction+IOR / Mixed
   Materials sliders, Phase 23) + "Shadows" combo (Phase 25) + "RT
   Debug" window (Phase 24), all
   docked beside the Viewport instead of overlapping it
        │
End Swapchain Render Pass
        │
Write timestamp 4 (BOTTOM_OF_PIPE) — closes the Graphics interval
        │
Queue Submit → Present
```

**`FrameRenderer::drawFrame()` split** (docs/planning/roadmap.md's "Refactor backlog"
#1, done): the walkthrough above spans 7 private methods now
(`readbackFrameStats()`, `recordComputePass()`, `recordRayTracingPass()`
(added in Phase 24), `recordShadowPass()`,
`recordRefractionCopy()`, `recordScenePass()`, `recordUIPass()`) instead
of one ~440-line function - `drawFrame()` itself is ~182 lines of pure
per-frame ordering (resize checks, fence/acquire, one call per pass
above, submit/present). Pure extraction, no behavior change - every
barrier, timestamp write, and gating condition above is exactly where it
was before the split, just inside a named method instead of inline.

