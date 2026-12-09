# §51. Structure analysis: `VulkanContext` is half resource owner, half settings bag (2026-12-05)

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§50](050-rt-diffuse-gi.md) · next: [§52](052-code-tograph-cleanup.md)

Not a bug - nothing renders wrong. It is a structural finding from a
code graph (graphify, AST extraction of `include/` + `src/`, plus the
shaders) built after Phase 26, recorded here because it decides how the
next refactor is cut.

**What the graph showed.** `VulkanContext` is the most connected node
(224 edges: 160 member functions, 38 member-field types across ~35
classes) and has the highest betweenness of anything in the code (0.338);
its own cluster's cohesion is 0.031. Almost all callers are
`FrameRenderer`. The second most connected node, `FrameRenderer::init()`
(114 edges), is a measurement artifact more than a design fact: it spans
`FrameRenderer.cpp:22-1176` because every pass is registered there as a
`[this]` lambda and the whole ImGui panel (~410 lines, `:766-1176`) is
one of them, so every per-frame call inside a lambda is attributed to
`init()`. 102 of its 104 inferred call edges go to `VulkanContext`
getters/setters (spot-checked 18 against the source; all correct).

**Two kinds of members.** Reading the header against those edges splits
`VulkanContext` cleanly:
- *Resource ownership* (creates/destroys Vulkan objects): core
  (instance..depth buffer, rebuilt by `resizeSwapchain()`), scene targets
  plus the 4 viewport-baked pipelines (rebuilt by `resizeSceneTarget()`),
  IBL (`initEnvironment()`), GPU culling (`initCullingResources()`),
  shadow map, ray tracing (only when `rtReady()`).
- *Per-frame state* (plain values, no GPU objects): ~25 UI-tunable render
  settings (light, shadow bias, LOD thresholds, alpha/sort/textures,
  refraction, mixed materials, ground plane, RT toggles); scene
  simulation (instance positions/velocities, spin, camera, projectile,
  collision/restitution, deltaTime clamp); frame stats (visible counts,
  cluster counts, GPU timing) that only `FrameRenderer` writes *and* reads.

**Consequence for the split.** The existing `init*()` stages already are
the natural resource sub-objects. The hard part is two cross-cutting
couplings: `buildRtInstances()` reads simulation state, and the RT images
/ RT descriptors depend on the scene-target size and the IBL cubemaps;
`resizeSceneTarget()` touches scene targets, 4 pipelines, both RT images
and the IBL descriptor at once. Order chosen: frame stats and render
settings first (no lifecycle change, verifiable by pixel A/B), scene
simulation next, resource sub-objects after, ray tracing last.

**One latent invariant bypass found on the way.** `setLod1ScreenSize()`/
`setLod2ScreenSize()` keep `lod1 >= lod2`, which `culling.comp`'s
if/else-if chain relies on. `initSceneData()` instead assigns
`lod2ScreenSize_ = lod1ScreenSize_ * lod2DetailRatio()` directly
(`VulkanContext.cpp:1025`), bypassing that check. It cannot trigger with
the shipped meshes (LOD2 has 76 faces vs. LOD1's 289, ratio < 1), but a
LOD2 mesh with more triangles than LOD1 would silently cross the
thresholds. Routing it through the setter (part of the settings split)
closes it.

**Step 1 done (2026-12-06).** Two moves, no behavior change:
- Frame stats: the LOD visible counts, the coarse-pass cluster counts and
  `GpuTiming` (now `FrameStats::GpuTiming`) became a `FrameStats` struct (`frame/FrameStats.h`), held
  as `FrameRenderer::stats_`. `readbackFrameStats()` still writes it
  after the fence wait, and the ImGui panel still reads it in the same
  frame; only the storage moved.
- Render settings: light direction/color/intensity, shadow bias, both LOD
  thresholds, grid alpha, transparency sort, textures, refraction + IOR,
  mixed materials + stride, ground plane on/off + albedo, and the RT
  debug/shadow/GI toggles (+ rays per pixel, fallback-debug tints) moved
  into a header-only `RenderSettings` class, owned by `VulkanContext` and
  reached through `settings()`. Names, defaults and clamps are
  unchanged; about 70 `FrameRenderer` call sites became
  `context->settings().X()`. Default member initializers only, so
  `initEnvironment()`'s sun-disk bake still sees the default light
  direction.

What deliberately stayed in `VulkanContext`:
- `sceneColorEverRendered`: `resizeSceneTarget()` resets it, so it
  describes the scene target's state, not a frame statistic.
- `rtReady()`/`rtShadowsAvailable()`/`rtGiAvailable()`: capabilities,
  not settings. `rtShadowsActive()`/`rtGiActive()` combine a capability
  from `VulkanContext` with a toggle from `settings()`; they were added
  to `FrameRenderer` here and moved to `VulkanContext` in step 5.
- `resetLod2ScreenSizeToMeshDefault()` and `groundPlane()`: they need
  mesh triangle counts / own GPU geometry.
- Collision radius, restitution, the deltaTime clamp and spin: these
  belong to the scene-simulation group, step 2.

The LOD2 startup default now goes through `setLod2ScreenSize()`, which
closes the invariant bypass above. Verification: 5 scripted
`tools/verify` runs (default, LOD2 slider, ground plane, RT shadows,
`-DisableRt` resize), 0 validation lines, 0 differing viewport pixels
against the pre-split baseline for every pixel-stable shot after each of
the two commits, and identical GPU Culling Stats panel numbers.

**Step 2 done (2026-12-06): scene simulation.** The grid's rest
formation, live positions and blast velocities, the shared spin, the
collision radius, restitution, the deltaTime clamp and the `Projectile`
moved into `SceneSimulation` (`core/SceneSimulation.h/.cpp`, no Vulkan
includes), owned by `VulkanContext` as `scene()`. Choices:
- **Thin wrapper for the GPU side.** `SceneSimulation::update()` is pure
  CPU. `VulkanContext::updateInstanceSimulation(dt)` keeps its name and
  its single call site in `Application::mainLoop()`; it now runs
  `scene_.update(dt)` and then the unchanged `objectBuffer_`/
  `clusterBuffer_` uploads, so the upload can't be forgotten and its
  timing didn't move.
- **Projectile included.** The collision sweep reads the projectile's
  segment and calls `stop()` on a hit, so it moves with the simulation
  instead of the sweep reaching across classes. `Camera` stays in
  `VulkanContext` (it is the viewer, not simulated).
- **deltaTime clamp included.** Its ImGui section is "Simulation Timing";
  `Application` reads it through `scene()`.
- **`boundingSphereRadius_` copied, not moved.** It is mesh-derived and
  also feeds the GPU object buffer and the culling screen-size test, so
  `VulkanContext` keeps it; `SceneSimulation::init()` receives a copy for
  the mutual-collision separation distance and to seed the collision
  radius, as `initSceneData()` did before.

The update body moved verbatim (only `OBJECT_COUNT` became a local
`objectCount` equal to the position count), so the floating-point results
cannot change. To prove that rather than assume it, a self-test was added
first, in its own commit: `RENDERER_SIM_SELFTEST=1` runs 240 fixed 1/60 s
steps with one scripted projectile (fired down -Z from the default camera
position into the grid) in the main loop's exact order, then prints an
FNV-1a checksum of all positions, velocities, the spin angle and the
projectile state, and exits. Before the move: `hit=1
checksum=0x8965ce179624ce49`, identical on two runs. After the move: the
same value. The 4 pixel-stable screenshot shots stay at 0 differing
pixels (one `ground` run differed only in the grid's spin angle and
re-ran at 0 px twice, so it was treated as a stray key press during the
run); 0 validation lines throughout.

**Step 3 done (2026-12-06): resource sub-objects.** Three GPU resource
groups moved into classes in `vulkan/context/`, owned by `VulkanContext`
as `shadow()`, `ibl()` and `culling()`, one commit each:
- **`ShadowResources`** — shadow map, its depth-only render pass and
  framebuffer, shadow pipeline. Creation stays two-phase because the
  grid, projectile and ground-plane descriptor sets bind the map's
  view/sampler before the render pass exists: `createMap()` where
  `shadowMap_.create()` was, `createPass()` where the pass/framebuffer/
  pipeline were. (The ground plane was a third reader the plan had not
  listed; the compiler found it.)
- **`IblResources`** — environment/irradiance/prefiltered cubemaps, BRDF
  LUT, skybox and IBL descriptor sets. The ~380-line bake moved verbatim
  into `bake(device, pool, lightDirection)`; only the three context
  members it read became parameters. The RT shadow/GI images stay in
  `VulkanContext` (they belong to ray tracing, step 4) and are passed to
  `createDescriptor()`; `resizeSceneTarget()` and `writeRtDescriptors()`
  reach the IBL objects through `ibl_`. The live skybox pipeline stays in
  `VulkanContext`: its viewport is baked in, so it is rebuilt on resize
  with the other three scene-target pipelines.
- **`CullingResources`** — object buffer, camera/light frustum UBOs, the
  shadow pass's light-culled instance set, cluster buffers, compute
  descriptor set and the fine/coarse/sort pipelines. The per-LOD
  visible/indirect buffers stay in `LODMesh` (they are the geometry
  pass's vertex input); `createPipelines()` gets their handles as a
  `CullingLodBuffers` struct. `OBJECT_COUNT`/`CLUSTER_COUNT` are passed in
  as counts so the class does not include `VulkanContext.h`. The LOD
  buffers are now allocated after the culling buffers rather than
  between the object and frustum buffers; nothing depends on that order.

Every group's `destroy()` keeps the old relative order and is called
where the members used to be destroyed. This step changes object
lifetimes rather than math, so the validation layer was the main check:
0 lines after each commit across the 5 standard shots, a new `rtresize`
run (RT shadows on, then two resizes: exercises `updateRtImages()` and
`writeRtDescriptors()` through `ibl_`) and the sim self-test's full
init/cleanup. The 4 pixel-stable shots stayed at 0 differing pixels, the
self-test checksum stayed `0x8965ce179624ce49`, and the GPU Culling
Stats panel numbers matched the baseline.

**Step 4 done (2026-12-06): ray tracing.** The BLAS, TLAS, RT shadow
and GI output images, RT descriptor sets, geometry table, the debug/
shadow/GI pipelines and the three availability flags moved into
`RayTracingResources` (`vulkan/context/`), owned by `VulkanContext` as
`rt()`. Step 4 came last because RT is the group most tied to the rest:
- **Images created without RT.** They are the IBL set's bindings 3/4, so
  `createImages()` runs in `initEnvironment()` before
  `ibl_.createDescriptor()` whether or not RT exists, and
  `resizeSceneTarget()` calls `recreateImages()` before refreshing the
  IBL bindings and (with RT) the RT descriptor sets.
- **BLAS built in the LOD loop.** Each LOD's vertex/index counts go out
  of scope after its loop iteration, so `buildBlas(lod, ...)` is called
  there; `create()` (TLAS, geometry table, descriptor sets, pipelines)
  runs at the old point after the ground plane and takes the geometry
  table entries and the IBL environment/irradiance views as arguments.
- **`buildRtInstances()` stays in `VulkanContext`.** It turns scene
  positions, spin, projectile, ground-plane setting and the BLAS
  addresses into TLAS instances; like `lightViewProj()`, it reads scene
  state, not RT resources. `writeRtDescriptors()` stays as a one-call
  forwarder that adds `ibl_`'s cubemaps.

Verification added three RT runs to the scripted suite: GI on, the RT
Debug view, and GI on followed by two resizes. The RT Debug shot is
pixel-stable (0 px between two baseline runs, viewport and full window),
so it joins the pixel A/B. The GI shot is not: `rtGI.rgen` seeds its
random bounce directions from `frameCounter_`, which keeps advancing
while `RENDERER_START_PAUSED` holds the scene, so two identical runs
differ by ~480k pixels of noise. It is judged by exit code (validation)
and by eye. Result: 9/9 runs with 0 validation lines (including
`-DisableRt`), 0 px for every pixel-stable shot including the RT Debug
panel, the same `[RT] BLAS built: 968 / 289 / 76` line, and the
unchanged sim self-test checksum.

**Step 5 done (2026-12-06): ImGui debug panels.** The ~370-line panel
body (dock layout and the Viewport / GPU Culling Stats / Lighting /
Shadow Map / RT Debug windows) moved out of `FrameRenderer::init()`'s
`ImGuiPass` lambda into `DebugPanels` (`ui/DebugPanels`), owned by
`FrameRenderer` as `panels_`, together with the four ImGui texture IDs
and the Viewport's queued resize request. The body moved verbatim
(dedented); `ImGuiPass` is now `beginFrame()`, `panels_.draw(stats_)`,
`render(cmd)`. Two details:
- **Resize handshake.** `drawFrame()` asks `takeResizeRequest()`, calls
  `resizeSceneTarget()`, then `onSceneTargetResized()` re-registers the
  scene, RT and GI textures and clears the request: the same order as
  before.
- **`rtShadowsActive()`/`rtGiActive()` moved to `VulkanContext`.** The
  frame passes and the panels both need them, and they only combine
  `rt()` capability with a `settings()` toggle. The panels still call
  them (not a cached value) right after the combos, so a combo change
  shows its sub-controls in the same frame.

`DebugPanels` is the UI, not a `VulkanContext` resource, so it lives in
`ui/` next to `ImGuiLayer` (the backend). Verification: the same 9 runs,
0 validation lines; 0 px on every pixel-stable viewport; in the full
window the panels are identical too, apart from the GPU timing digits
(which differ between any two runs) and the window frame. This closes
the split: `VulkanContext` now owns the core Vulkan objects, the scene
targets and their pipelines, plus the six sub-objects `settings()`,
`scene()`, `shadow()`, `ibl()`, `culling()`, `rt()`.

**Post-split graph check (2026-12-06).** graphify re-run on
`include/`, `src/` and `shaders/` after step 5 (C++ by AST, the 22 GLSL
files by LLM extraction since the AST pass has no GLSL support): 1,691
nodes, 3,192 edges, 97 communities. `VulkanContext` dropped from 224 to
115 edges and `FrameRenderer::init()` from 114 to 40 (the panel left
it); betweenness only moved 0.338 -> 0.322, because `VulkanContext` is
still the root of the ownership tree. Of the 34 communities it touches,
24 are reached through 1-2 edges each: a member's type (and its getter),
i.e. plain ownership; five of the six sub-objects are reached through
their field edge alone (`ibl_` also through `ibl()` and
`writeRtDescriptors()`). The other 10 carry its remaining logic: own fields and
constants, the scene-target accessors and viewport pipelines, the
cross-object checks (`rtShadowsActive()`, `lod2DetailRatio()` and
friends), the simulation-to-GPU code (`updateInstanceSimulation()`,
`lightViewProj()`, `buildRtInstances()`) and the init/resize
orchestration. The same chained-call caveat as below applies: callers
of `context->rt().X()` count against `rt()`, and each file that names
the type gets its own `VulkanContext` stub node, so caller counts are
low.

**The one cohesive group left: scene targets + viewport pipelines.**
Checked against the source, not the graph. Eleven members share one
reason to change (the Viewport size):

| Member | Created | Rebuilt by `resizeSceneTarget()` | Destroyed in `cleanup()` |
|---|---|---|---|
| `sceneRenderPass_` | `initCore()` | no (format only) | with the targets |
| `sceneColorTarget_`, `sceneColorDepth_`, `sceneFramebuffer_` | `initCore()` | yes | late block |
| `sceneColorCopy_`, `refractionDescriptor_` | `initCore()` | yes | late block |
| `pipeline_`, `transparentPipeline_`, `refractivePipeline_` | `initCore()`, after `initEnvironment()` | yes | late block |
| `skyboxPipeline_` | end of `initEnvironment()` | yes | early, before `ibl_` |
| `sceneColorEverRendered_` | flag | reset to false | - |

Only `FrameRenderer` and `DebugPanels` read them (about 20 sites,
`sceneColorTarget()` most often). A `SceneTargetResources` sub-object
would be about as clean as step 4, with the same kind of friction:
- The pipelines take other groups' layouts: the grid descriptor's
  (`descriptor_`, still in `VulkanContext`), `ibl_.descriptor()` and
  `ibl_.skyboxDescriptor()`.
- Creation is interleaved with IBL (targets, then `initEnvironment()`,
  which also sizes the RT images from the target, then the pipelines),
  so it needs two stages: `createTargets(w, h)` and
  `createPipelines(layouts...)`. The skybox pipeline is the last object
  `initEnvironment()` creates, right before `pipeline_`, so moving it
  into stage 2 keeps the Vulkan create order.
- `cleanup()` destroys `skyboxPipeline_` early and the rest in one later
  block, and resize uses a third order; keeping both exactly needs a
  separate skybox destroy, or a ruling that the order is irrelevant.
- Resize stays orchestration in `VulkanContext`: after the targets come
  `rt_.recreateImages()`, `ibl_.descriptor().updateRtImages()` and
  `writeRtDescriptors()`.

Gain: 11 members, about 12 getters and most of `resizeSceneTarget()`
leave `VulkanContext`. Unlike steps 1-5 it would not separate mixed
responsibilities, only tidy, so it is not planned (roadmap item 5).
Prerequisite if it is ever done: the verification suite has no run that
uses the transparent/refractive pipelines or `sceneColorCopy_`/
`refractionDescriptor_`; add a refraction run, with and without a
resize, before taking the baseline.

**Caveat about the tool.** The AST graph resolves only the first link of
a chained call: `context->camera().getViewMatrix()` produces an edge to
`camera()` but none to `Camera::getViewMatrix()`. "Who calls X" questions
against the graph miss accessor-chained callers; confirm with a text
search.
