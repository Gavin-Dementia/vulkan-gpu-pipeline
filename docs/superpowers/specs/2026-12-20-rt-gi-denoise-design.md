# Phase 27 — RT GI Denoising — Design

Status: Approved 2026-12-20. Implemented 2026-12-20 (Phase 27,
`docs/TECHNICAL_NOTES.md` §53). Expands the "Phase 27 —
Denoising" section of `2026-12-04-ray-tracing-gi-design.md`, and replaces
its camera-only reprojection with per-pixel object motion (see
"Constraints").

## Intent

Phase 26's one-bounce RT diffuse GI (`shaders/rtGI.rgen`) works, but with
1–16 independent samples per pixel and no accumulation every lit surface
is covered in grain that re-randomizes each frame, so the whole frame
shimmers (`docs/planning/roadmap.md`, "Open / not yet started";
decision §50 "Noise"). The goal is to turn "Indirect diffuse: Ray traced"
from a mode you can switch on but not really look at into one that is
clean enough to compare against IBL irradiance by eye.

## Goals

- Stable, low-noise RT GI at the default 4 rays/pixel. 1 ray/pixel should
  also be usable after a short settle time.
- Clean **while things move**: the grid's shared spin (on by default,
  1 rad/s, `SceneSimulation::updateSpin`), blast motion, the projectile
  and camera motion. Not just on a frozen frame.
- No visible ghosting trails behind spinning or flying instances and no
  smearing across silhouettes.
- A/B against the undenoised result, and a debug view of what the
  denoiser is doing.

## Non-goals

- Denoising RT shadows (Phase 25's output is one hard shadow ray, not
  noisy in the same way).
- A raster G-buffer. RT primary rays already provide all per-pixel
  surface data.
- Multi-bounce GI, RT reflections, or a path-traced reference mode (those
  stay "later extensions").
- Textured bounce albedo (still a Phase 26 limitation).

## Anti-goals

- Ghosting that looks worse than the noise it replaces (e.g. a red-clay
  smear following a monkey after the ground plane is toggled).
- Blurring GI across depth/normal edges so that the contact areas and the
  color bleeding Phase 26 made visible disappear.
- Changing anything when RT GI is off: the default IBL path must stay
  pixel-identical (0 px A/B), and so must "Shadows: Ray traced" alone.
- Breaking `RENDERER_DISABLE_RT=1` / non-RT devices.

## Constraints found in the code

- **Everything moves.** Every grid instance spins about its own centre by
  default, and blasted instances translate. Reprojecting with the
  previous view-projection alone (what the original spec said) would
  reject or ghost on every monkey. So reprojection needs the hit point's
  position **in the previous frame**, i.e. per-pixel motion.
- TLAS instances carry their instance id in `instanceCustomIndex`
  bits 0–15 (grid `i`, projectile `OBJECT_COUNT`, ground plane
  `OBJECT_COUNT + 1`) and the BLAS / material slot in bits 16–17
  (`VulkanContext::buildRtInstances()`). The model matrix is
  `translate(position_i) * spin` for the grid, `translate(pos)` for the
  projectile and plane.
- `rtShadow.rchit` is shared by the shadow and GI pipelines, so its
  `PrimaryPayload` (t, n, origin, slot) must stay in step with
  `rtShadow.rgen`, `rtShadow.rmiss` and `rtGI.rgen`.
- The GI image (`RayTracingResources::giImage()`, RGBA16F, scene-target
  sized, recreated on viewport resize) stores rgb = irradiance and
  a = primary hit distance. Both lit fragment shaders read it by
  `gl_FragCoord` through IBL set binding 4 and use `a` for
  `rtDistanceAgrees()` (`shaders/common/pbr.glsl`). The denoised output
  has to keep that contract.
- The RT pass is recorded in `FrameRenderer`'s "RayTracingPass" lambda.
  `frameCounter_` already seeds the per-frame random numbers.
- RT push constants are already checked against `maxPushConstantsSize`
  (`RtGiPush` is 192 bytes); a bigger push may fail the 256-byte minimum.
- Compute precedent: `culling.comp` / `sortInstances.comp` in the
  Compute stage. Debug-texture precedent: the "RT GI" ImGui image in
  `DebugPanels`.

## Approaches considered

| | Approach | Trade-off | Verdict |
|---|---|---|---|
| A | Camera-only reprojection + à-trous (original spec) | Simplest, but the scene spins by default, so history is rejected or ghosted on every instance. Only clean on a frozen scene. | Rejected by the user's choice of "clean while moving" |
| **B** | **Per-pixel motion from the RT primary hit (object-space hit point × previous instance transform) + temporal accumulation + variance-guided à-trous (simplified SVGF)** | Roughly twice A's work: a previous-transform buffer, a wider payload, and history images for depth/normal/instance. Handles spin, blasts and the projectile. | **Chosen by the user** |
| C | Spatial-only filter (bigger à-trous, no history) | No history, no ghosting, but 1–4 spp needs a very wide blur to look calm, which erases contact detail and bleeding. | Rejected |

## Design

### Frame flow (RT GI on)

```
RayTracingPass:
  rtGI.rgen  -> giRaw (rgb noisy irradiance, a = primary t)
             -> giGBuffer (world normal, instance id, motion / previous UV)
  barrier
DenoisePass (compute, new):
  1. temporal: reproject, validate, blend with history -> giHistory[cur],
     moments[cur] (luminance mean, mean², history length)
  2. variance estimate from moments (spatial fallback while history is short)
  3. N à-trous iterations (ping-pong), edge-stopping on depth, normal,
     luminance/variance; iteration 1's output is fed back as next frame's
     history (SVGF convention)
  -> giDenoised (rgb denoised, a = this frame's primary t, unchanged)
Graphics: triangle.frag / triangle_refractive.frag sample giDenoised
          at IBL binding 4 (same contract as giImage today)
```

With "Denoise" off, the temporal and à-trous passes are skipped, and a
resolve dispatch copies the raw image into `giImage_` (same values as
today). So the IBL descriptor set, which both frame slots share, never
has to be rewritten at runtime. (This was a planning call, 2026-12-20.)

### Motion

- `PrimaryPayload` gains the object-space hit point and the instance id
  (from `gl_InstanceCustomIndexEXT & 0xFFFF`). `rtShadow.rgen` / `.rmiss`
  are updated to the same struct; their output does not change.
- A new per-frame buffer of **previous-frame** object-to-world matrices,
  indexed by instance id (`OBJECT_COUNT + 2` entries), uploaded by the
  CPU from last frame's `buildRtInstances()` inputs. The raygen computes
  `prevWorld = prevModel[id] * objPos`, projects it with the previous
  view-projection (new push / buffer field), and writes the previous
  pixel position.
- First frame, resize, ground-plane toggle, projectile spawn, formation
  reset: history is invalid for the affected pixels or for the whole
  frame (see "Reset" below).

### Temporal accumulation

- History is valid when the previous pixel is on screen, the previous
  instance id matches, the normals agree (dot above a threshold) and
  the depths agree (relative tolerance, same spirit as
  `rtDistanceAgrees()`). Sampling is bilinear over the 2×2 footprint,
  using only the taps that pass.
- Blend: `alpha = max(1 / historyLength, 1/32)`. History length is capped
  at 32 and reset to 1 on rejection. Moments (mean and mean of squares
  of luminance) are accumulated the same way.
- A primary miss (sky) writes zero and history length 0, as today.

### Spatial filter

- Variance = moments-based while history length ≥ 4, otherwise a 7×7
  spatial estimate.
- À-trous: 5×5 B3-spline kernel, step size 1, 2, 4, 8, 16. Weights use
  depth (with screen-space depth gradient), normal (`pow(max(0, dot), 128)`)
  and luminance (`|ΔL| / (σ_l * sqrt(variance))`). These are the
  standard SVGF values; the builder tunes them on screen.
- Iteration count: 5 by default, exposed as a slider (1–5).

### UI ("Lighting" window, under "Indirect diffuse: Ray traced")

- "Denoise" checkbox, default **on**.
- "Denoise view" combo: Final / Temporal only / Raw / History length
  (heatmap) / Variance. All five show in the existing "RT GI" debug
  image. Final / Temporal only / Raw also drive the viewport (the chosen
  stage is what binding 4 holds), so A/B is visible in place. The
  heatmap and variance views are debug-image only, because they are not
  irradiance.
- "À-trous iterations" slider.
- "Reset history" button.

### Reset

History is cleared for the whole frame on: first RT GI frame, toggling
RT GI or Denoise on, viewport resize (images recreated), ground-plane
toggle, rays-per-pixel change, light direction / colour / intensity
change, ground albedo change, and the "Reset history" button. Camera and
instance motion are *not* resets; reprojection handles them.

## Decided by the user

- Clean while moving (spin, blasts, projectile, camera), not just on a
  frozen frame, so per-pixel object motion is in scope.
- Approach B as above, including the UI and the debug views listed.

## Calls made by Claude (open to correction)

- Motion is computed in the raygen from a previous-transform buffer,
  not by keeping a second (previous) TLAS.
- Iteration 1's à-trous output feeds the next frame's history, as in
  SVGF, not the raw temporal result.
- The history cap is 32 frames. The full reset list is above. Dragging a
  light slider resets every frame, so GI stays noisy while you drag.
- Heatmap and variance views are shown only in the RT GI debug image,
  not in the viewport.
- Transparent and refractive instances are still traced as opaque, and
  denoised like any other surface.
- The denoise pass is a new compute dispatch recorded right after the
  GI trace inside the RT stage. No new `PassStage`, unless the builder
  finds the stage split cleaner.

## Left to the builder

- Image formats (expected: RGBA16F colour, RG16F moments plus
  history length, packed normal + instance id), and whether depth comes
  from `a` or a separate R32F.
- Exact descriptor layout for the denoise compute set(s), and how the
  ping-pong pairs map onto the two frame slots.
- Edge-stopping constants and the rejection thresholds, tuned on screen.
- Where the previous-transform buffer lives (`RayTracingResources` is
  the natural owner) and whether previous view-projection travels by push
  constant or by that buffer (watch the 256-byte push limit).

## Verification

- Default settings, and "Shadows: Ray traced" alone: 0 px A/B against the
  pre-Phase-27 build (`tools/verify/diff-shots.py`).
- RT GI + Denoise on, spin running, ground plane on: no shimmer, bleeding
  still visible, no trails behind spinning monkeys. Same during a blast
  and with a projectile in flight.
- 1 ray/pixel: settles within about one second of the camera stopping.
- Resize, `RENDERER_DISABLE_RT=1`, and every RT mode on at once: 0
  validation errors.
- RT + denoise GPU time recorded at 1 and 4 rays/pixel (Phase 10
  timestamps).
