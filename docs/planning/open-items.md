# Open items / known simplifications

> Moved out of the single-file `TECHNICAL_NOTES.md` (now an [index](../TECHNICAL_NOTES.md)). `§N` refers to a decision in [`../decisions/`](../decisions/).

- **Texture-based PBR materials are implemented** (§25) — a `Material`
  class, albedo/normal/metallic-roughness/AO all sampled in
  `triangle.frag`, using a real sourced CC0 material (ambientCG's
  `Bricks097`) as of §42, not the original self-generated placeholders.
  All 3 LODs have real UV data as of Phase 23 (`assets/suzanne_lod1_uv.obj`/
  `suzanne_lod2_uv.obj`, Blender-decimated from `suzanne_pbr.obj` - closes
  the gap that had needed a UV-preserving decimation tool this environment
  didn't have; see docs/planning/roadmap.md's Phase 8/Phase 23 notes). Material params
  are still shared by all 343 grid instances by default (the projectile
  gets its own distinct push-constant values, and Phase 23 M2 lets a
  configurable subset of the grid diverge too via `mixedMaterialsEnabled()`
  - see §46) — fully independent per-instance material variation beyond
  that is still future work.
- **IBL is complete, all 3 milestones** (§33/§34/§35) — a procedurally
  baked environment cubemap, a live skybox, a diffuse irradiance cubemap,
  a specular-prefiltered mip-chain cubemap, and a BRDF integration LUT
  all exist; `triangle.frag`'s ambient term is now full split-sum
  image-based lighting (diffuse + specular), replacing the original flat
  `0.03 * albedo` constant entirely. Remaining, unrelated limitation: no
  live re-bake on a light-direction change - all of this is baked once
  at startup from whatever `lightDirection_` is at that moment (§33).
- **Shadow mapping is implemented** (§22) for the single directional
  light — depth-only `ShadowPass`, 3×3 PCF, tunable bias, light-frustum
  culling as of §28 (GPU-culled indirect draw, same shared
  `culling.comp` dispatch as the camera path), and a scatter-aware scene
  radius as of §29 (`lightViewProj()`'s frustum size now grows with a
  projectile blast instead of being a fixed constant). Remaining gap:
  the scene-radius computation only considers grid instances, not the
  projectile's own position (§29) — a deliberate, accepted omission, not
  an oversight.
  **Open (reported 2026-12-04): "fish-scale" artifact at shadow edges up
  close.** With the camera right against an instance (most visible after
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
- **LOD is implemented** (§15) as 3 buckets, runtime-tunable since §26
  (data, not a shader constant), screen-space-projected-size-based since
  §32 (not a flat world-space distance), and `lod2ScreenSize_`'s default
  is mesh-detail-derived since §40 (`lod1ScreenSize_ = 120px` stays a
  manual anchor; `lod2ScreenSize_`'s startup value is now
  `lod1ScreenSize_ * lod2DetailRatio()` ≈ 19.5px for the current assets,
  not an independent hand-picked constant). Both remain live-tunable
  sliders regardless of their derived defaults. A bucket with 0 instances
  this frame still costs a full `vkCmdDrawIndexedIndirect` call — fine at
  3 LOD levels, would need revisiting (e.g. skip empty buckets, or a 4th
  "culled entirely" bucket merge) if the LOD count grows.
- **Hierarchical (coarse + fine) culling is implemented** (§31) — a
  64-cluster coarse pass gates the existing 343-object fine pass. At this
  instance count (6 fine workgroups) it has no measurable performance
  payoff; the value was closing the named architectural gap and
  demonstrating the two-stage GPU-driven pattern correctly, not a perf
  win yet. Remaining gap: cluster membership is static/index-based, not
  re-clustered by proximity, so a heavily-scattered projectile blast
  degrades the coarse pass's rejection efficacy (correctness is
  unaffected — see §31's containment proof).
- **The dockable Viewport target is live-resized as of §36** — dragging
  the panel border now recreates the offscreen scene target at the new
  pixel size (applied at the top of the next frame, not mid-frame) rather
  than stretching a fixed 1280×720 image. No debounce during an active
  drag (a real, accepted per-frame stall while dragging, see §36) and no
  live re-bake of IBL's baked-once assets (§33/§34/§35) - those stay
  correct regardless of viewport size since they're not resolution-
  dependent.
- **The window/swapchain itself is live-resized as of §39** — the GLFW
  window is resizable, `vkAcquireNextImageKHR`/`vkQueuePresentKHR`'s
  out-of-date/suboptimal codes are handled, and a minimized window pauses
  the main loop instead of building an invalid 0-sized swapchain. Same
  no-debounce tradeoff as §36's viewport resize (a `vkDeviceWaitIdle`
  stall per frame while actively dragging the window border).
- **Texture sampling is implemented and validated** (#13), and reunited
  with the primary demo mesh for LOD0 as of Phase 8 milestone 2 (§25) —
  `assets/suzanne_pbr.obj` has real `vt` data, unlike the original
  `suzanne.obj`. LOD1/LOD2 followed as of Phase 23 - see the PBR materials
  item above.
- **Projectile collision is swept as of §41** — the grid-impact test
  sweeps `[previousPosition(), position()]` against every instance's
  collision sphere and finds the earliest hit along that segment, closing
  the discrete point-check tradeoff §20 accepted and §37 later flagged as
  newly reachable. Mutual instance-vs-instance collision (§21/§30) is
  unaffected — it was never the concern this gap named, since it's driven
  by damped velocity impulses, not a single fast-moving projectile.
- **Alpha blending + GPU-side transparency sort landed as of §43** —
  `transparentPipeline_`, `sortInstances.comp`, and `gridAlpha()` exist,
  proven with the shared brick material at reduced alpha. **All 3 gaps
  this section originally left open are now closed, Phase 23:** the
  actual jelly/glass/liquid shading model landed as global-toggle
  refraction/IOR (§45); mixed opaque+transparent scenes landed as
  GPU-bucketed per-instance material selection, off by default (§46);
  and the projectile's blend order relative to the grid is now
  interleaved at the correct coarse position instead of always drawn
  last (§47).
- **Material texture sampling is now a runtime toggle, default off, as
  of §44** — `texturesEnabled()` gates all 4 material texture samples in
  `triangle.frag`; off reproduces Phase 8 milestone 1's flat PBR look
  exactly, on reproduces Phase 20's real brick material exactly. An
  explicit instruction, not this document's own judgment that
  texture-off is the better permanent default (see §44's own
  interview-relevant note).
- **Ray tracing covers infrastructure (§48, Phase 24), hard shadows
  (§49, Phase 25) and one-bounce diffuse GI (§50, Phase 26)**. Both are
  opt-in ("Shadows: Ray traced", "Indirect diffuse: Ray traced"); the
  GI is denoised by Phase 27's simplified SVGF (§53), which leaves it noisy only
  while a light slider is dragged. Bounce albedo ignores textures,
  and the optional ground plane occludes in RT but not in the shadow
  map (§50). Known simplifications: every grid instance is traced with
  LOD0's BLAS regardless of its raster LOD, so pixels where raster drew
  LOD1/LOD2 near silhouettes fall back to the shadow map (§49);
  transparent/refractive instances are traced as opaque, so they cast
  fully opaque RT shadows; shadows are hard (one ray, no soft penumbra);
  the TLAS is fully rebuilt every frame rather than refit.
- **`VulkanContext` mixes resource ownership with per-frame state**
  (§51). Step 1 done (2026-12-06): frame stats moved to `FrameRenderer`,
  render settings to `RenderSettings`. That also fixed the latent LOD2
  issue the analysis found (`initSceneData()` set the threshold by direct
  assignment, bypassing the `lod1 >= lod2` invariant). Step 2 done
  (2026-12-06): scene simulation moved to `SceneSimulation`. Step 3 done
  (2026-12-06): shadow map, IBL and culling resources moved to
  `ShadowResources`/`IblResources`/`CullingResources`. Step 4 done
  (2026-12-06): ray tracing moved to `RayTracingResources`. Step 5 done
  (2026-12-06): the ImGui panel moved out of `FrameRenderer::init()`
  into `DebugPanels`. The split is complete.
