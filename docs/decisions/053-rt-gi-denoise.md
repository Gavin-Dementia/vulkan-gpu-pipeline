# §53. RT GI denoising (Phase 27): per-pixel motion from the RT hit, simplified SVGF, resolve pass always on

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§52](052-code-tograph-cleanup.md) · next: [§54](054-exe-output-dir.md)

Phase 26's one-bounce RT GI (§50) was severely noisy: 1–16 independent
samples per pixel, re-randomized every frame. Phase 27 adds a denoiser,
a simplified SVGF (Schied et al. 2017): temporal accumulation driven by
per-pixel motion, then a variance-guided à-trous filter. It is on by
default whenever "Indirect diffuse: Ray traced" is active. Design:
`docs/superpowers/specs/2026-12-20-rt-gi-denoise-design.md`. Plan:
`docs/superpowers/plans/2026-12-20-rt-gi-denoise-phase27.md`
(local, not in git).

**Frame flow.** `rtGI.rgen` no longer writes `giImage_` directly. It
writes three images owned by the new `GiDenoiser`
(`vulkan/raytracing/`, held by `RayTracingResources`):

- `raw` (RGBA16F): rgb = noisy irradiance, a = primary t;
- `surface` (RGBA32F): xy = octahedral world normal, z = primary t
  (0 = miss), w = instance id bits;
- `motion` (RGBA32F): xy = previous pixel centre, z = distance from the
  previous camera, w = 1 if the previous position was in front of it.

`GiDenoiser::record()` then runs compute dispatches inside
`FrameRenderer::recordRayTracingPass()`, right after the trace:
temporal → à-trous × N → resolve. The **resolve** pass always runs when
RT GI is on. It writes `giImage_` (IBL binding 4) with the same contract
as Phase 26 (rgb = irradiance in `irradianceMap`'s convention, a = this
frame's primary t). With "Denoise" off it is a plain copy of `raw`. So
`pbr.glsl` and the IBL descriptor set, which both frame slots share,
never change at runtime. No new `PassStage`: the "Ray Tracing" GPU
timestamp now covers TLAS build + traces + denoise.

**Why motion comes from the RT hit.** The scene has no G-buffer and no
velocity buffer. Monkeys spin and get blasted, so a camera-only
reprojection (what the original 2026-12-04 GI design sketched) would
smear every moving instance. The primary ray already knows what it hit,
so `PrimaryPayload` gains the object-space hit point (taken before the
terminator offset) and the instance id. The raygen computes
`prevWorld = prevModel[id] · objPos` and projects it with last frame's
view-projection. Last frame's transforms live in a per-frame-slot
storage buffer (`RtMotionData`, RT binding 6, HOST_VISIBLE | COHERENT,
`kRtMotionInstances = 345` matrices indexed by instance id: grid 0..342,
projectile 343, ground plane 344). `FrameRenderer` fills it from
`VulkanContext::rtInstanceTransforms()`, the same matrices
`buildRtInstances()` uses. A second "previous" TLAS was rejected: it
would double the AS build cost for 345 matrices of data.
`RtGiPush` stays 192 bytes.

**Temporal pass** (`giTemporal.comp`). It does a bilinear reprojection
over the 2×2 footprint. A tap is used only when it is on screen, has the
same instance id, has a normal dot above 0.9, and its stored distance
matches `motion.z` within `0.02·d + 0.05` (the `rtDistanceAgrees()`
tolerance). The weights are renormalized over the valid taps. Blend
`alpha = max(1/length, 1/32)`, with the history length capped at 32.
Luminance moments (E[L], E[L²]) accumulate the same way. While the
history is shorter than 4 frames, the variance comes from a 7×7 spatial
estimate over same-instance taps instead. A sky pixel writes zero and
length 0, so it is never accepted as history.

History, moments and the surface copy are ping-pong pairs indexed by
**frame parity** (`frameCounter & 1`), not by frame slot. Both frame
slots share one history chain. Picking the pair by `currentFrame` would
make two in-flight frames read the same half. All denoise images are
storage images kept in GENERAL. There are no samplers: the temporal pass
does its own bilinear weighting.

**À-trous** (`giAtrous.comp`). 5×5 B3-spline kernel (1/16, 1/4, 3/8,
1/4, 1/16), step `1 << i` (1, 2, 4, 8, 16), so the full chain covers
61×61 pixels. The passes ping-pong `temporal → atrous[0] → atrous[1] →
atrous[0] …`, and Final reads the last output. The edge stops are the
standard SVGF ones:

- depth: `exp(-|Δt| / (σz·|∇t·offset| + 1e-4))`, σz = 1, with a
  screen-space depth gradient (one-sided at instance edges);
- normal: `pow(max(0, n·nq), 128)`;
- luminance: `exp(-|ΔL| / (4·sqrt(gauss3×3(variance)) + 1e-4))`.

Sky taps and taps on another instance weigh 0. The instance-id test is
what keeps the filter from blurring across neighbouring monkeys whose
depths happen to be close. Variance propagates with the squared weights,
so each pass's luminance stop is stricter than the last. As in SVGF,
iteration 0 also writes its output into this frame's history half
(keeping the length in a). The next frame then accumulates onto a
lightly filtered history. The chain runs in every view, not only Final,
so the history does not depend on which view is selected. These SVGF
values were kept: on screen they already removed the grain without
visible over-blur, so no tuning was needed.

**Reset.** `FrameRenderer::updateGiDenoiseInputs()` compares a signature
each GI frame and calls `requestReset()` when it changes. The signature
covers: light direction, colour and intensity; ground plane on/off and
albedo; rays per pixel; scene extent; `SceneSimulation::formationGeneration()`
(R-key reset); and Denoise on/off. The first GI frame after any frame
without GI also resets, as do a resize (`GiDenoiser::recreate()`) and
the "Reset history" button. Camera and instance motion are not resets:
reprojection handles them.

**UI** ("Lighting" window, under the Indirect diffuse combo while RT GI
is active):

- "Denoise" (default on);
- "Denoise view": Final / Temporal only / Raw / History length /
  Variance;
- "A-trous iterations" (1–5, default 5);
- "Reset history".

Final, Temporal only and Raw drive the viewport. History length and
Variance are heatmaps, which are not irradiance. They show only in the
"RT Debug" window's GI image (`GiDenoiser::debugImage()`), and the
viewport keeps Final.

**Cost.** "Ray Tracing" GPU timestamp with RT GI on (RT shadows off,
ground plane off, RTX 5070 Ti, default 1296×759 window, includes the
TLAS rebuild):

| | Denoise off | Denoise on |
|---|---|---|
| 1 ray/pixel | 0.23 ms | 0.62–0.66 ms |
| 4 rays/pixel (default) | 0.49 ms | 0.88–0.94 ms |

The denoiser costs about 0.4 ms at either ray count. With Denoise off
the numbers match §50's 0.218 / 0.482 ms, so the always-on resolve copy
costs nothing measurable.

**Result.** On one paused frame with the ground plane on at 4
rays/pixel:

- **Raw** is the Phase 26 grain.
- **Temporal only** and **Final** are both smooth.
- The red-clay bleeding on the monkeys' undersides stays visible.
- There is no dark or bright rim against the sky.

At 1 ray/pixel, during a blast with the camera turning, no trails and no
grain were visible. The Variance heatmap is black on the sky and hottest
at edges and creases. The History length heatmap (Task 2) climbs to the
cap on a still camera with the spin running, and reads short only at
disocclusions and on the projectile.

**Verification.**

- Default settings and "Shadows: Ray traced" alone: 0 differing
  viewport pixels against the pre-Phase-27 build after every task
  (spin paused at startup).
- 0 validation lines with GI + Denoise on, with a resize mid-
  accumulation, with RT Debug + RT shadows + RT GI on together plus a
  projectile and two resizes, and with `RENDERER_DISABLE_RT=1`.
- **Not checked:** shimmer over time and settling time. Screenshots
  cannot show either, and they were not measured with a frame capture.

**Known limitations:**

- GI stays noisy while you drag a light slider, because every change
  resets the history.
- Bounce albedo still ignores textures (§50).
- Transparent and refractive instances are traced and denoised as
  opaque.
- A newly spawned projectile, and pixels just disoccluded, start with a
  history length of 1. They rely on the spatial variance estimate and
  the à-trous filter, so they read slightly blurrier for a few frames.
