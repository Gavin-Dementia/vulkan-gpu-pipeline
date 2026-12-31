# Open items / known simplifications

> Moved out of the single-file `TECHNICAL_NOTES.md` (now an [index](../TECHNICAL_NOTES.md)). `§N` refers to a decision in [`../decisions/`](../decisions/).

Only what is not done is listed here. What was built, phase by phase, is in
[`roadmap.md`](roadmap.md). Remove an item when it is resolved.

## Open

- **Shadow-map "fish-scale" artifact at shadow edges up close (§22,
  reported 2026-12-04).** With the camera right against an instance (most visible after
  a blast), shadow-map shadow edges show rows of overlapping rounded steps.
  The diagnosis is analysis of a paused frame only; no fix was tried, and
  the RT-shadows comparison (below) hasn't been done yet. It has three
  stacked causes:
  (1) *Resolution aliasing.* The 2048² map covers the whole scene
  orthographically, with radius ≥ 24 that grows with blast scatter
  (§29). That is ≥ ~0.023 units per texel, so up close one texel covers
  many pixels, stretched further at grazing light angles.
  (2) *Curved steps.* The shadow sampler is `LINEAR` with
  `compareEnable = VK_FALSE` (`VulkanShadowMap.cpp`), so `calcShadow()`
  compares against bilinearly *interpolated depth*. Across an occluder
  edge that interpolated depth crosses the receiver's depth along a
  curve, not a texel-aligned line.
  (3) *Nine copies of that curve.* The 3×3 PCF taps are one texel apart,
  so the curve is repeated nine times, giving the scale pattern.
  To confirm: the same view with "Shadows: Ray traced" (Phase 25, §49)
  should show none of it, because RT doesn't sample the shadow map.
  Candidate fixes, cheapest first:
  (a) hardware comparison sampling (`compareEnable = VK_TRUE` +
  `sampler2DShadow`), which compares before filtering, so the curves
  become smooth gradients;
  (b) fit the light frustum to the camera's visible region instead of
  the whole scene;
  (c) cascaded shadow maps.
- **Soft ray-traced shadows (§49).** RT shadows are hard: one ray, no
  penumbra. They were deferred to Phase 27, but its denoiser only covers GI.
- **RT GI stability was not measured (§53).** Shimmer over time and settling
  time were judged on single frames only.
- **Later ray-tracing extensions** (not designed yet): multi-bounce GI, RT
  reflections replacing the prefiltered-cubemap specular term, a path-traced
  reference mode, per-material hit groups.
- **Refraction leftovers (§45):** a real reprojected (not hand-tuned)
  refraction offset, a "Refraction Strength" slider, and a wrap-lighting
  fake-subsurface approximation for jelly.
- **Independent per-instance materials (§25, §46).** All grid instances share
  one set of material params; Mixed Materials only lets a configurable subset
  use the special material.
- **Undecided: `visibleInstanceBufferSpecial`/`indirectDrawBufferSpecial`
  allocation (§46).** Both are always allocated at worst-case size, even with
  Mixed Materials off. Whether to change that is still being discussed.

## Known simplifications (accepted)

- **IBL is baked once at startup (§33/§34/§35).** There is no live re-bake
  when the light direction changes.
- **Projectile shadow can be clipped (§29).** Remaining gap: the shadow
  map's scene-radius computation only considers grid instances, not the
  projectile's own position. Deliberate, not an oversight.
- **Empty LOD buckets still cost a draw (§15).** A bucket with 0 instances
  this frame still issues a full `vkCmdDrawIndexedIndirect` call. Fine at 3
  LOD levels; revisit if the LOD count grows.
- **Culling clusters are static (§31).** Membership is index-based, not
  re-clustered by proximity, so a heavily scattered blast makes the coarse
  pass reject less. Correctness is unaffected.
- **No resize debounce (§36, §39).** Dragging the Viewport panel border or
  the window border stalls on every frame of the drag.
- **Ray tracing (§48, §49, §50, §53):**
  - Every grid instance is traced with LOD0's BLAS regardless of its raster
    LOD, so pixels near silhouettes where raster drew LOD1/LOD2 fall back to
    the shadow map (shadows) or the irradiance cubemap (GI).
  - Transparent and refractive instances are traced and denoised as opaque,
    so they cast fully opaque RT shadows.
  - The TLAS is fully rebuilt every frame rather than refit.
  - GI is noisy while a light slider is dragged, because each change resets
    the history.
  - Bounce albedo ignores textures.
  - The optional ground plane occludes in RT but not in the shadow map, and
    blasted instances can pass through it.

## Long-term goals

- GPU-driven rendering as a research direction. Neural-rendering hybrid
  approaches are still under consideration for graduate study.
- Use the project as a foundation for future rendering experiments.
