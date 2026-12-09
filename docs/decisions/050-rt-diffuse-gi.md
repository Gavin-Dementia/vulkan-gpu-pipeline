# §50. One-bounce ray-traced diffuse GI (Phase 26): same primary ray, irradiance-convention output, ground plane

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§49](049-rt-shadows.md) · next: [§51](051-vulkancontext-split.md)

Phase 26 adds a runtime "Indirect diffuse: IBL irradiance / Ray traced
(1 bounce)" choice ("Lighting" window, default IBL irradiance). Ray
traced mode replaces only the irradiance-cubemap term of the ambient
light; the prefiltered specular IBL term is unchanged.

**Output convention: replace `irradiance`, not `irradiance * albedo`.**
`irradianceMap` stores `(1/π)∫L cosθ dω` (the LearnOpenGL convolution),
which is why raster ambient is `kD * irradiance * albedo`. `rtGI.rgen`
samples bounce directions with a cosine-weighted pdf (`cosθ/π`), so the
Monte Carlo estimator of that same integral is just the mean incoming
radiance over the samples. The GI image's rgb is therefore a drop-in
for the cubemap lookup: `pbr.glsl`'s `sceneIrradiance()` returns one or
the other, and the raster shader keeps applying `kD`, the (possibly
textured) albedo and AO exactly as before. The spec said "replaces
`irradiance * albedo`"; replacing the irradiance alone is the same
result with the per-pixel albedo staying in raster, where the texture
is.

**What a bounce sees.** A bounce ray that misses samples
`environmentCubemap_` (RT set binding 4). A bounce ray that hits returns
the diffuse light leaving that point toward the primary hit:
`albedo_b · (sunRadiance · max(n_b·L, 0) · visibility / π + irradianceMap(n_b))`.
Visibility is one more shadow ray, traced exactly as in `rtShadow.rgen`.
The `irradianceMap(n_b)` term (binding 5) is sky light reaching the
bounce point, unoccluded like raster IBL. Strictly that is a second
bounce of sky light. Without it every bounce point not facing the sun
would be black, and RT GI would come out darker overall than the IBL it
replaces, which would make the A/B comparison mostly about brightness.

**Material slots without per-object materials.** Closest-hit already
picks the geometry-table entry from `instanceCustomIndex` bits 16–17
(§49). Phase 26 returns that index in the payload as a material slot,
and raygen maps it to a diffuse albedo: 0 (grid, LOD0) = white, the
same value `gridMat` pushes in raster; 2 (projectile, LOD2 BLAS) =
black, because the projectile is metallic = 1 and has no diffuse part;
3 (ground plane) = `groundAlbedo()`, sent in the push constant so the
color picker updates RT and raster in the same frame. Texture maps are
ignored at bounce points (the grid counts as white even with textures
on), a documented simplification until per-material hit groups exist.

**Ground plane.** Floating white monkeys against open sky show almost
no color bleeding, so the spec called for visible bounce geometry.
`GroundPlane` is an 80×80 quad at y = −11 (the grid's bottom row is at
−9 and a monkey's bounding radius is ~1.49), red clay
`(0.8, 0.25, 0.2)` by default so the tint on the monkeys' undersides is
unmistakable. It is drawn with the opaque `pipeline_` right after the
skybox, before any grid bucket, so transparent grid instances blend over
it. It is never culled and **not** drawn into the shadow map: it only
receives shadows, and drawing it there would self-shadow it. Its own
UBO + descriptor follow the projectile's pattern (one mutable UBO can't
hold two model matrices in one command buffer). With RT it has its own
BLAS (2 triangles), geometry-table entry 3, and TLAS instance index
`OBJECT_COUNT + 1` while enabled. The toggle defaults **off** so the
default frame stays pixel-identical. Colored walls (optional in the
spec) were left out: the red floor under white monkeys is enough to
show bleeding.

**Same agreement test as RT shadows.** The GI image's alpha is the
primary hit distance. `sceneIrradiance()` uses the GI value only where
it agrees with the fragment's own camera distance, through the same
`rtDistanceAgrees()` helper `sceneShadow()` now calls (identical math,
factored out). Elsewhere (LOD1/LOD2 silhouettes, sky) it falls back to
the cubemap. "Show GI fallback (cyan)" tints those pixels, like the
magenta shadow-map view. The flag lives in the free
`SceneData.lightDirection.w` (1 = active, 2 = active + tint), so
`SceneData` stays 128 bytes.

**Separate pipeline, separate image.** GI is its own pipeline
(`rtGI.rgen` + the shadow pipeline's closest-hit and both miss shaders)
writing its own image (`rtGiImage_`, RGBA16F, IBL set binding 4, RT set
binding 3), instead of a combined shadow+GI raygen. GI and RT shadows
are independent toggles, the Phase 25 shaders stay untouched apart from
the payload's new `slot` field, and the duplicated primary ray costs
little. The two traces write disjoint images, so `RayTracingPass` needs
no barrier between them; `recordRayTracingPass()` batches both images'
layout transitions into the same two barrier calls, and adds the GI
image only on frames that trace GI. Like the RT image, `rtGiImage_`
exists even without RT, because the IBL set always binds it.
`RtGiPush` (192 bytes: camera, light direction, sun radiance, ground
albedo, frame index + rays per pixel) gets the same
`maxPushConstantsSize` check as `RtShadowPush`. The RT set grew to 6
bindings; `RayTracingDescriptor::update()` now takes an
`RtDescriptorResources` struct, and `VulkanContext::writeRtDescriptors()`
replaced the two duplicated per-slot update loops (init and resize).

**Noise.** 1–16 rays per pixel ("GI rays/pixel", default 4), with a new
PCG-hashed seed every frame and no accumulation. In practice the noise
is **severe** (observed 2026-12-05): every lit surface is covered in
heavy per-pixel grain that re-randomizes each frame, so the whole frame
shimmers, and the bounce color reads as speckle rather than as a smooth
tint. 1 ray/pixel is far worse than the default 4, and 16 only thins
the grain. Two things make it worse than "1 spp" suggests: the sky is
bright and covers most of the hemisphere, so a sample that escapes to
the sky versus one that hits a nearby monkey's shadowed side differ by a
large factor (high variance per sample); and nothing is shared between
pixels or frames. That's the expected behaviour of an unfiltered
estimator, not a bug in it (the mean is correct, see the convention
paragraph above). Temporal accumulation and an à-trous filter (Phase 27)
are what turn it into a usable image, which makes Phase 27 the next
priority.

**Known simplifications:** bounce albedo ignores textures; the plane
occludes the sun for RT shadows and RT GI visibility but not for the
shadow map (with the light below the plane the two shadow modes
disagree); blasted instances can pass through the plane (no collision
with it); the plane is not counted in the GPU culling stats.

**Cost.** "Ray Tracing" GPU timestamp with RT GI on (RT shadows off,
plane on, RTX 5070 Ti, ~904×684 viewport, includes the TLAS rebuild):
**0.218 ms at 1 ray/pixel, 0.482 ms at the default 4**, against
0.15–0.17 ms for RT shadows alone (§49).

**Verification.** Default settings: 0 differing viewport pixels against
the pre-Phase-26 build (spin paused at startup). "Shadows: Ray traced"
alone: also 0 differing pixels, which shows the `rtDistanceAgrees()`
refactor changed nothing. 0 validation lines in every run: plane on/off,
GI on/off, GI + RT shadows + RT Debug together, window resize with GI
on, a projectile in flight, LOD2 forced, light below the plane, and
`RENDERER_DISABLE_RT=1` (both RT combos greyed out, plane still drawn
with shadow-map shadows). With the plane and GI on, the monkeys'
undersides and the lower rows pick up a red-clay tint, and fallback
cyan stays a thin silhouette rim at the default LODs, widening (but not
spilling into silhouettes) with LOD2 forced.
