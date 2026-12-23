# Technical Notes — Vulkan GPU-Driven Pipeline

A running log of design decisions, problems encountered, and the reasoning
behind each choice. Written to survive the gap between "I built this" and
"I can explain why I built it this way" — the gap that matters in an
interview.

This file is the **index**. The entries themselves live in
[`decisions/`](decisions/), one file per numbered decision. Source code and
the other docs cite them as `TECHNICAL_NOTES.md §N`; look `§N` up in the
table below. (Until 2026-12-09 this was a single 4,400-line file.)

---

## Why this document exists

Most of the boilerplate Vulkan code here was AI-assisted. That's fine —
what isn't fine is being unable to explain a design decision because it
was never really *made*, just accepted. This document is the record of
the decisions that *were* made: what problem each one solved, what
alternative was rejected, and what broke along the way.

---

## How it is organized

| Part | File |
|---|---|
| Decisions §1-§54 | [`decisions/NNN-*.md`](decisions/), listed below by topic and by number |
| Bugs encountered (and what they taught) | [`decisions/bugs.md`](decisions/bugs.md) |
| Open items / known simplifications | [`planning/open-items.md`](planning/open-items.md) |
| Glossary | [`architecture/glossary.md`](architecture/glossary.md) |

**Adding a decision:** create `decisions/NNN-short-slug.md` with the next
free number (`# §N. Title` as its heading, the same nav line as its
neighbors), add it to both lists below, and update the previous entry's
"next" link. Numbers are never reused or renumbered. A later change to
an old decision gets a short forward note in the old file, not a rewrite
(see [`guides/dev-workflow.md`](guides/dev-workflow.md) §1).

---

## Architecture overview

Where the decisions sit in the running program (`§N` = entry below).

```
Application
└── VulkanContext
    ├── initCore()              instance → device → swapchain → depth →
    │                            renderpass → pipeline → framebuffer
    ├── initSceneData()         3× OBJ load (LOD0/1/2), vertex/index
    │                            buffer per LOD, 7×7×7 instance grid,
    │                            optional ground plane (§50); with RT:
    │                            BLAS per LOD, per-slot TLAS, RT
    │                            pipelines (see §48, §49, §50)
    └── initCullingResources()  shared object buffer, 3× {visible-
                                 instance buffer, indirect draw buffer}
                                 (one pair per LOD — see §15), frustum
                                 uniform buffer, compute descriptor/pipeline
        └── FrameRenderer
            └── FrameGraph (DAG)
                ├── GPUCullingPass   [Compute] — coarse per-cluster
                │                     frustum test, then fine per-object
                │                     frustum test + screen-space-size LOD
                │                     fan-out (see §31, §32)
                ├── RayTracingPass   [RayTracing, only with RT and RT Debug,
                │                     RT shadows or RT GI on] — TLAS
                │                     rebuild + RT Debug view or RT shadow
                │                     rays, + one-bounce GI rays and
                │                     their compute denoise chain
                │                     (see §48, §49, §50, §53)
                ├── ShadowPass       [Shadow, own render pass] — depth-only,
                │                     draws all instances from the light's
                │                     view (see §22)
                ├── GeometryPass     [Graphics, depends on CullingPass +
                │                     ShadowPass] — skybox draw (see §33)
                │                     + 1 indexed-indirect draw per LOD,
                │                     samples the shadow map (or the RT
                │                     shadow image, §49) and the
                │                     irradiance cubemap (or the RT GI
                │                     image, §50); renders to
                │                     the offscreen scene target, not the
                │                     swapchain directly (see §24)
                └── ImGuiPass        [UI, own render pass = the swapchain's]
                                      — dockable Viewport (samples the scene
                                      target) + debug windows (see §24)
```

The split into `initCore` / `initSceneData` / `initCullingResources` was a
deliberate refactor once `init()` became a god function — see
[§12 Refactor: splitting init()](decisions/012-refactor-split-init.md).

---

## Decisions by topic

**FrameGraph and frame structure:** [§1](decisions/001-framegraph-dag.md), [§4](decisions/004-compute-graphics-stages.md), [§5](decisions/005-compute-to-graphics-barrier.md), [§11](decisions/011-gpu-readback-timing.md), [§23](decisions/023-gpu-timestamps.md)

**Buffers, memory and meshes:** [§2](decisions/002-staging-buffers.md), [§3](decisions/003-ubo-host-visible.md), [§8](decisions/008-index-buffer-dedup.md), [§9](decisions/009-instancing-input-rate.md), [§16](decisions/016-mesh-recentering-bounds.md)

**GPU culling and LOD:** [§6](decisions/006-sphere-frustum-test.md), [§7](decisions/007-atomic-compaction.md), [§10](decisions/010-shared-view-matrix.md), [§15](decisions/015-lod-per-lod-compaction.md), [§26](decisions/026-lod-distance-thresholds.md), [§28](decisions/028-light-frustum-culling.md), [§31](decisions/031-hierarchical-culling.md), [§32](decisions/032-screen-space-lod.md), [§40](decisions/040-lod2-mesh-detail-threshold.md)

**Textures and materials:** [§13](decisions/013-texture-pipeline.md), [§25](decisions/025-texture-pbr-materials.md), [§42](decisions/042-ambientcg-materials.md), [§44](decisions/044-texture-toggle.md)

**Lighting, shadows and IBL:** [§19](decisions/019-pbr-cook-torrance.md), [§22](decisions/022-shadow-mapping.md), [§29](decisions/029-light-scene-radius.md), [§33](decisions/033-ibl-cubemap-sky.md), [§34](decisions/034-ibl-diffuse-irradiance.md), [§35](decisions/035-ibl-specular-brdf-lut.md)

**Transparency and special materials:** [§43](decisions/043-transparency-gpu-sort.md), [§45](decisions/045-refraction-ior.md), [§46](decisions/046-mixed-materials.md), [§47](decisions/047-projectile-transparent-order.md)

**Ray tracing:** [§48](decisions/048-rt-infrastructure.md), [§49](decisions/049-rt-shadows.md), [§50](decisions/050-rt-diffuse-gi.md), [§53](decisions/053-rt-gi-denoise.md)

**Simulation, input and interaction:** [§17](decisions/017-projectile-ubo.md), [§18](decisions/018-mouse-look-camera.md), [§20](decisions/020-grid-collision-scatter.md), [§21](decisions/021-mutual-collision-clipping.md), [§27](decisions/027-click-to-fire-after-ctrl.md), [§30](decisions/030-collision-impulse-hybrid.md), [§37](decisions/037-resize-stall-deltatime-clamp.md), [§38](decisions/038-camera-vertical-controls.md), [§41](decisions/041-swept-projectile-collision.md)

**UI, viewport and resize:** [§14](decisions/014-imgui-descriptor-pool.md), [§24](decisions/024-dockable-viewport.md), [§36](decisions/036-live-resize-viewport.md), [§39](decisions/039-live-resize-swapchain.md)

**Code structure and refactors:** [§12](decisions/012-refactor-split-init.md), [§51](decisions/051-vulkancontext-split.md), [§52](decisions/052-code-tograph-cleanup.md), [§54](decisions/054-exe-output-dir.md)

---

## Decisions by number

| § | Decision | Topic |
|---|---|---|
| 1 | [FrameGraph as a DAG, not a fixed pipeline](decisions/001-framegraph-dag.md) | FrameGraph and frame structure |
| 2 | [Staging buffer for all GPU-resident data](decisions/002-staging-buffers.md) | Buffers, memory and meshes |
| 3 | [Uniform Buffer stays HOST_VISIBLE — no staging](decisions/003-ubo-host-visible.md) | Buffers, memory and meshes |
| 4 | [Compute and Graphics as separate FrameGraph stages](decisions/004-compute-graphics-stages.md) | FrameGraph and frame structure |
| 5 | [Explicit memory barrier between compute write and graphics read](decisions/005-compute-to-graphics-barrier.md) | FrameGraph and frame structure |
| 6 | [Sphere-Frustum test over AABB-Frustum](decisions/006-sphere-frustum-test.md) | GPU culling and LOD |
| 7 | [Compaction via atomic counter, not a fixed-size visibility array](decisions/007-atomic-compaction.md) | GPU culling and LOD |
| 8 | [Index buffer with vertex deduplication](decisions/008-index-buffer-dedup.md) | Buffers, memory and meshes |
| 9 | [Instancing: per-vertex vs. per-instance vertex input rate](decisions/009-instancing-input-rate.md) | Buffers, memory and meshes |
| 10 | [Camera view matrix shared between culling and rendering](decisions/010-shared-view-matrix.md) | GPU culling and LOD |
| 11 | [GPU readback timing: record-time vs. execute-time](decisions/011-gpu-readback-timing.md) | FrameGraph and frame structure |
| 12 | [Refactor: splitting `init()`](decisions/012-refactor-split-init.md) | Code structure and refactors |
| 13 | [Texture pipeline: Image/ImageView/Sampler as a parallel resource model to Buffer](decisions/013-texture-pipeline.md) | Textures and materials |
| 14 | [ImGui's descriptor pool requirements aren't the same as the app's](decisions/014-imgui-descriptor-pool.md) | UI, viewport and resize |
| 15 | [LOD pivot: from a single culling output to 3 parallel per-LOD compaction sets](decisions/015-lod-per-lod-compaction.md) | GPU culling and LOD |
| 16 | [Mesh recentering + bounding sphere computed from actual vertex bounds](decisions/016-mesh-recentering-bounds.md) | Buffers, memory and meshes |
| 17 | [Mouse-fired projectile needs its own UBO and descriptor set](decisions/017-projectile-ubo.md) | Simulation, input and interaction |
| 18 | [Camera look control: QE + arrow keys replaced with mouse-look](decisions/018-mouse-look-camera.md) | Simulation, input and interaction |
| 19 | [PBR milestone 1: Cook-Torrance lighting, no new textures](decisions/019-pbr-cook-torrance.md) | Lighting, shadows and IBL |
| 20 | [Grid collision + scatter: `objectBuffer_` goes from write-once to per-frame](decisions/020-grid-collision-scatter.md) | Simulation, input and interaction |
| 21 | [Mutual instance collision — fixing post-scatter clipping](decisions/021-mutual-collision-clipping.md) | Simulation, input and interaction |
| 22 | [Shadow mapping: a third render pass, and bugs that only show up geometrically](decisions/022-shadow-mapping.md) | Lighting, shadows and IBL |
| 23 | [GPU timestamp performance instrumentation: reusing an existing safe-readback pattern](decisions/023-gpu-timestamps.md) | FrameGraph and frame structure |
| 24 | [Dockable ImGui viewport: why not Qt, and why fixed-resolution](decisions/024-dockable-viewport.md) | UI, viewport and resize |
| 25 | [Texture-based PBR materials: a `Material` class, and a NaN bug the placeholder assets made inevitable](decisions/025-texture-pbr-materials.md) | Textures and materials |
| 26 | [LOD distance thresholds: piggyback on the existing FrustumData upload, not a new buffer](decisions/026-lod-distance-thresholds.md) | GPU culling and LOD |
| 27 | [Left-click-to-fire intermittently not registering right after releasing Ctrl](decisions/027-click-to-fire-after-ctrl.md) | Simulation, input and interaction |
| 28 | [Light-frustum culling for the shadow pass, and re-verifying the camera path's plane extraction first](decisions/028-light-frustum-culling.md) | GPU culling and LOD |
| 29 | [`lightViewProj()`'s scene radius: fixed constant → derived from live scatter state](decisions/029-light-scene-radius.md) | Lighting, shadows and IBL |
| 30 | [Mutual instance collision: from pure positional pushout to a velocity-impulse + positional-correction hybrid](decisions/030-collision-impulse-hybrid.md) | Simulation, input and interaction |
| 31 | [Hierarchical (coarse + fine) GPU culling](decisions/031-hierarchical-culling.md) | GPU culling and LOD |
| 32 | [LOD thresholds: from flat world-space distance to screen-space projected size](decisions/032-screen-space-lod.md) | GPU culling and LOD |
| 33 | [Image-Based Lighting, Milestone 1: cubemap infrastructure + procedural sky](decisions/033-ibl-cubemap-sky.md) | Lighting, shadows and IBL |
| 34 | [Image-Based Lighting, Milestone 2: diffuse irradiance convolution](decisions/034-ibl-diffuse-irradiance.md) | Lighting, shadows and IBL |
| 35 | [Image-Based Lighting, Milestone 3: specular prefilter + BRDF LUT](decisions/035-ibl-specular-brdf-lut.md) | Lighting, shadows and IBL |
| 36 | [Live-resized viewport target](decisions/036-live-resize-viewport.md) | UI, viewport and resize |
| 37 | [Live-resize's `vkDeviceWaitIdle` stall × §20's uncapped `deltaTime` — diagnosed, then fixed as an opt-in toggle](decisions/037-resize-stall-deltatime-clamp.md) | Simulation, input and interaction |
| 38 | [Camera controls: Space/Ctrl vertical movement, UI-reveal moved off Ctrl - and the duplicated-key-check bug that move exposed](decisions/038-camera-vertical-controls.md) | Simulation, input and interaction |
| 39 | [Live-resized window / swapchain](decisions/039-live-resize-swapchain.md) | UI, viewport and resize |
| 40 | [Mesh-detail-derived LOD2 threshold](decisions/040-lod2-mesh-detail-threshold.md) | GPU culling and LOD |
| 41 | [Swept projectile collision](decisions/041-swept-projectile-collision.md) | Simulation, input and interaction |
| 42 | [Real PBR material sourcing (ambientCG)](decisions/042-ambientcg-materials.md) | Textures and materials |
| 43 | [Transparency: alpha blending + GPU-side back-to-front sort](decisions/043-transparency-gpu-sort.md) | Transparency and special materials |
| 44 | [Master texture toggle, default off](decisions/044-texture-toggle.md) | Textures and materials |
| 45 | [Refraction/IOR shading (Phase 23 M1), previous-frame capture instead of a render-pass split](decisions/045-refraction-ior.md) | Transparency and special materials |
| 46 | [Mixed opaque + special-material instances (Phase 23 M2), real GPU bucketing over a `discard` shortcut](decisions/046-mixed-materials.md) | Transparency and special materials |
| 47 | [Projectile transparent draw-order interleaving (Phase 23 M3), coarse bucket-level placement over an exact sort](decisions/047-projectile-transparent-order.md) | Transparency and special materials |
| 48 | [Ray tracing infrastructure (Phase 24): scored device selection, LOD0-only BLAS, per-slot TLAS](decisions/048-rt-infrastructure.md) | Ray tracing |
| 49 | [Ray-traced shadows (Phase 25): primary rays instead of a G-buffer, distance-agreement fallback](decisions/049-rt-shadows.md) | Ray tracing |
| 50 | [One-bounce ray-traced diffuse GI (Phase 26): same primary ray, irradiance-convention output, ground plane](decisions/050-rt-diffuse-gi.md) | Ray tracing |
| 51 | [Structure analysis: `VulkanContext` is half resource owner, half settings bag (2026-12-05)](decisions/051-vulkancontext-split.md) | Code structure and refactors |
| 52 | [Unused-function and module-dependency check with code_tograph (2026-12-09)](decisions/052-code-tograph-cleanup.md) | Code structure and refactors |
| 53 | [RT GI denoising (Phase 27): per-pixel motion from the RT hit, simplified SVGF, resolve pass always on](decisions/053-rt-gi-denoise.md) | Ray tracing |
| 54 | [Executable output: `app.exe` directly in `build/bin/`, one per build tree (2026-12-23)](decisions/054-exe-output-dir.md) | Code structure and refactors |
