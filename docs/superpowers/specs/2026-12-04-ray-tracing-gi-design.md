# Ray-Traced Global Illumination — Design

Date: 2026-12-04
Status: Approved 2026-12-04. Phases 24-26 implemented (see `docs/roadmap.md`); Phase 27 not started

## Intent

Set the project's next direction, after Phase 23, to **hardware ray tracing
aimed at global illumination**. Today the only indirect light is baked-once
IBL (Phase 15): sky light only, no inter-object bounce, and nothing re-bakes
when the light moves. The goal is real one-bounce (later multi-bounce)
indirect diffuse light between scene objects, computed every frame, using a
full `VK_KHR_ray_tracing_pipeline` (raygen / closest-hit / miss shaders + a
shader binding table). The user picked this over inline ray queries in the
existing raster shaders because it is the architecture that scales to
multi-bounce and per-material hit shaders.

The particle scaffold (`src/vulkan/particles/`, commit `46127b0`) is left as
is. It is not part of this roadmap and not removed.

## Goals

- RT infrastructure that fits the existing structure: a new `FrameGraph`
  stage, classes following the existing `Vulkan*` per-resource pattern, and
  explicit `CMakeLists.txt` source lists.
- Per-frame TLAS that tracks the CPU-simulated grid (blast scatter, spin)
  and the projectile, so RT results match what raster draws.
- One-bounce ray-traced diffuse GI replacing the irradiance-cubemap diffuse
  ambient term, behind an ImGui toggle so it can be A/B compared with the
  existing IBL path.
- Every milestone builds cleanly and is visually verifiable in the running
  app, the same bar every earlier phase used.

## Non-goals

- Ray tracing transparent/refractive materials. RT treats every surface as
  opaque; Phase 21/23 transparency stays raster-only.
- A path-traced reference mode (listed as a possible later extension, not
  planned here).
- Supporting GPUs without RT. On such a GPU the app must still run with all
  RT features disabled, but no fallback GI is built for it.
- Particles.

## Anti-goals

- Breaking the existing raster path. With every RT toggle off, output must
  match pre-Phase-24 behavior.
- Silently picking the AMD iGPU. This machine has an RTX 5070 Ti and an AMD
  iGPU, and `VulkanDevice::pickPhysicalDevice()` currently takes the first
  suitable device.

## Constraints found in the code

- `VulkanDevice` enables only `VK_KHR_swapchain` and picks the first
  suitable GPU. RT needs `VK_KHR_acceleration_structure`,
  `VK_KHR_ray_tracing_pipeline`, `VK_KHR_deferred_host_operations`, plus the
  `bufferDeviceAddress` feature (core in 1.2/1.3; the instance already
  requests `VK_API_VERSION_1_3`).
- `VulkanBuffer::create()` does not chain `VkMemoryAllocateFlagsInfo`
  (`DEVICE_ADDRESS_BIT`), so no buffer can currently expose a device
  address. Vertex/index buffers (`VertexBuffer.cpp`, `IndexBuffer.cpp`) also
  lack `SHADER_DEVICE_ADDRESS` and
  `ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR` usage.
- Rendering is forward: there is no G-buffer. A pass that needs per-pixel
  surface data before `GeometryPass` runs has to get it from rays itself.
- LOD is chosen on the GPU (`culling.comp`); the CPU does not know each
  instance's LOD.
- Precedents to reuse: graceful feature degrade (Phase 10 timestamps), debug
  texture in an ImGui window (Phase 9 shadow map), one-frame-lag sampling of
  a previous result (Phase 23 M1 refraction copy), and adding a `PassStage`
  (Phase 11 / `docs/setup.md` §8).

## Approaches considered

| | Approach | Trade-off | Verdict |
|---|---|---|---|
| A | Inline `rayQuery` inside existing fragment/compute shaders | Least new infrastructure; every step stays inside raster. Awkward for multi-bounce and per-material hit logic. | Not chosen |
| **B** | **Full RT pipeline + SBT; GI computed in its own pass and composited into raster** | Large up-front infrastructure before anything visible, but scales to multi-bounce, per-material hit shaders, and RT reflections. Matches common production RTGI structure. | **Chosen by user** |
| C | Path-traced reference mode with accumulation | Most physically correct, but unrelated to the GPU-driven culling/LOD core and not real-time without denoising. | Possible later extension |

## Design

### Frame order

```
Compute (culling, sort)  →  AS build (TLAS refit/rebuild)  →  RayTracing (GI)
  →  Shadow  →  Graphics (triangle.frag samples GI image)  →  UI
```

A new `PassStage::RayTracing` is added after `Compute`, following the
Shadow-stage template. The TLAS build is recorded at the start of that stage,
with an AS-build → ray-tracing-shader barrier.

### Phase 24 — RT infrastructure + debug view

1. Device selection: score devices, prefer a discrete GPU that supports all
   RT extensions; fall back to any suitable device with RT disabled
   (`VulkanDevice::rayTracingSupported()`, same shape as the Phase 10
   timestamp query). Log the chosen device name.
2. Enable the extensions and features (`accelerationStructure`,
   `rayTracingPipeline`, `bufferDeviceAddress`) via a `pNext` feature chain;
   load the KHR entry points.
3. `VulkanBuffer`: optional device-address support (allocate flags +
   `getDeviceAddress()`). Vertex/index buffers gain the AS-input and
   device-address usages.
4. `VulkanAccelerationStructure` (new): one BLAS per LOD mesh, built once at
   startup. The projectile reuses LOD2's BLAS, as raster already does.
5. TLAS rebuilt every frame from the same CPU data `updateInstanceSimulation()`
   already writes to `objectBuffer_` (position + shared spin model matrix),
   plus the projectile when active. 344 instances is trivial to rebuild.
6. `VulkanRayTracingPipeline` (new): raygen / miss / closest-hit, plus the SBT
   built from the queried handle size and alignment.
7. Milestone visual: raygen writes a debug image (shading normal or instance
   ID) shown in a new "RT Debug" ImGui window, like the Shadow Map preview.
   Verify it lines up with the Viewport, including after a blast and during
   spin.

### Phase 25 — RT shadows

- Raygen casts primary rays from the camera; at each hit, one shadow ray
  toward the directional light. The result is an RT visibility image.
- `triangle.frag` gains an option to read visibility from this image (by
  `gl_FragCoord`) instead of `calcShadow()`. An ImGui toggle compares it
  against the existing shadow map.
- Why this comes before GI: the GI bounce needs exactly this shadow ray to
  light the bounce point, and hard shadows are the easiest RT output to
  verify by eye.

### Phase 26 — One-bounce diffuse GI

- At the primary hit, trace one cosine-weighted hemisphere ray. At its hit,
  closest-hit fetches vertex attributes through buffer device addresses,
  computes direct sun light at the bounce point (shadow ray from Phase 25)
  times albedo; a miss samples `environmentCubemap_`.
- Output: an indirect-diffuse image. `triangle.frag` replaces
  `irradiance * albedo` in the ambient term with it when "RT GI" is on;
  specular IBL is unchanged.
- To make bounce light actually visible, add a ground plane (and optionally
  two colored walls) as non-culled static geometry, both in raster and in the
  TLAS. Floating monkeys against open sky show almost no color bleeding.
  **Builder's call; revisit if the user objects.**

### Phase 27 — Denoising

Superseded by `2026-12-20-rt-gi-denoise-design.md`, which adds per-pixel
object motion (the grid spins by default, so camera-only reprojection
is not enough). The original sketch is kept below.

- One sample per pixel is noisy. Add temporal accumulation (reproject with
  the previous frame's view-projection; reset history on disocclusion via a
  depth/normal check) plus an à-trous spatial filter in compute.
- Needs per-pixel depth and normal history. The raygen's primary hit already
  has both, so it writes them out; no raster G-buffer is needed.

### Later extensions (listed in the roadmap, not designed here)

- Multi-bounce GI (recursive or iterative in raygen).
- RT reflections replacing the prefiltered-cubemap specular term.
- Path-traced reference mode (approach C), for checking GI against ground
  truth.
- Per-material hit groups, once per-object materials exist.

## Decided by the user

- Direction: ray tracing aimed at GI.
- Approach B: full RT pipeline + SBT.
- Particles: leave the scaffold alone, keep it out of this roadmap.

## Calls made by Claude (open to correction)

- Phase order: infrastructure → shadows → GI → denoise.
- The TLAS uses each instance's **LOD0 BLAS** regardless of the GPU-selected
  raster LOD. At 343 × 968 triangles this is cheap, and it avoids a GPU→CPU
  readback of LOD choices. Accepted cost: small silhouette mismatch where
  raster drew LOD1/2.
- Primary visibility comes from raygen primary rays, not a raster G-buffer
  (the forward renderer has none, and the RT pass runs before `GeometryPass`).
- Ground plane / walls added in Phase 26 for visible bounce light.
- Transparent and refractive instances are traced as opaque.

## Left to the builder

- Exact SBT layout and record packing.
- TLAS build flags (rebuild vs. update; `PREFER_FAST_TRACE` vs. `FAST_BUILD`).
- RT image formats and resolution (expected: match `sceneColorTarget_`,
  recreated on viewport resize like the other Phase 16 targets).
- Denoiser filter widths and iteration counts.
