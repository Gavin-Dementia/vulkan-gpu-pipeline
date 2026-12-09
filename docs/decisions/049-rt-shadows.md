# §49. Ray-traced shadows (Phase 25): primary rays instead of a G-buffer, distance-agreement fallback

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§48](048-rt-infrastructure.md) · next: [§50](050-rt-diffuse-gi.md)

Phase 25 adds a runtime "Shadows: Shadow map / Ray traced" choice
("Lighting" window, default Shadow map). Ray traced mode replaces the
shadow-map term with one hard shadow ray per pixel.

**Primary ray, not a G-buffer.** The renderer is forward-only, and the
RT pass runs *before* `GeometryPass`, so there is no depth/normal buffer
to start shadow rays from. `rtShadow.rgen` traces its own primary camera
ray per pixel of the RT image (same NDC/y-flip convention as
`rtDebug.rgen`). The RT image is sized to the scene target, so RT pixel
== raster `gl_FragCoord`. `rtShadow.rchit` fetches the hit triangle's
three vertices (position + normal) from the mesh buffers by device
address. It returns the hit distance, the world-space **smooth**
(barycentric-interpolated) normal, and a shadow-ray origin. Normals are
transformed by `transpose(mat3(gl_WorldToObjectEXT))`, the
inverse-transpose of object→world. Raygen traces one ray from that
origin toward `-lightDir` with `TERMINATE_ON_FIRST_HIT |
SKIP_CLOSEST_HIT | OPAQUE` and miss index 1: only
`rtShadowOcclusion.rmiss` writes "visible", so any hit means occluded.
Where the smooth normal faces away from the light, raster `NdotL` is 0
anyway, so the pixel is written occluded without tracing. Output: R =
visibility, G = primary hit distance (0 on a sky miss).

**Shadow terminator.** The first version used the face normal for both
the light-facing test and the origin offset (`hit + n·0.01`). On curved
areas the lit/unlit boundary then followed triangle facets, giving
jagged triangular shadow islands on the heads and faces. Switching only
the test to the smooth normal isn't enough. A ray leaving a flat facet
whose smooth normal faces the light can still clip the neighbouring
facets of the same convex region. So the origin is moved onto the curved
surface the vertex normals describe: `P' = P − Σ bᵢ·min(0, (P − Xᵢ)·nᵢ)·nᵢ`
(Hanika, "Hacking the Shadow Terminator", *Ray Tracing Gems II* ch. 4).
It is then pushed by 0.005 along the face normal on the ray's side. That
face normal is oriented to agree with the vertex normals rather than
taken from the API's winding convention (`gl_HitKindEXT`), so a
winding-convention mismatch can't flip the offset inward. A/B
screenshots show the facet islands mostly gone. Default mode stays
pixel-identical (0 differing pixels against the previous commit).

**Distance-agreement fallback.** The TLAS uses LOD0 for every grid
instance (§48), while raster may draw LOD1/LOD2. Near silhouettes the
two can disagree about which surface a pixel shows. Using RT visibility
there would paint one object's shadow state onto another. So
`sceneShadow()` in `pbr.glsl` compares G with the fragment's own
`length(worldPos - cameraPos)`. It uses R only when `|G - d| <= 0.02·d +
0.05`, and otherwise (and on sky pixels, G = 0) it calls `calcShadow()`.
Both return 1 = lit, so the rest of the shading is untouched. The
relative 2% covers depth precision and the LOD0-vs-LOD2 surface offset
at distance. The 0.05 floor covers close range. Verified with LOD1/LOD2
thresholds forced so all 329 visible instances drew LOD2: no speckles at
silhouettes.

**Seeing the fallback.** "Show shadow-map fallback (magenta)" (Lighting
window, only while RT shadows are active) sets `shadowParams.w = 2`.
`sceneShadow()` then records the fallback in a shader-global flag, and
`applyRtShadowDebug()` tints those pixels magenta after tonemapping. At
the default LODs only thin silhouette outlines fall back. With LOD2
forced, the bands get clearly wider, especially at the ears, where LOD2
and the LOD0 TLAS disagree the most. This is the tool for judging the
tolerance. The "Shadow Bias" slider now notes that it only affects those
fallback pixels while RT shadows are on.

**Default must be pixel-identical.** The toggle lives in the free slot
`SceneData.shadowParams.w` (1.0 = RT shadows active this frame), so
`SceneData` stays 128 bytes. With w = 0, `sceneShadow()` returns
`calcShadow()` before touching the RT image (a uniform branch).
Verified by A/B with spin paused at startup: the new shaders vs. the
same build with the old `calcShadow()` call restored gave 0 differing
viewport pixels.

**instanceCustomIndex encoding + geometry table.** Closest-hit needs to
know which mesh it hit, and the projectile uses LOD2's BLAS. Bits 0–15
of `instanceCustomIndex` stay the object index (grid 0..342, projectile
343), and bits 16–17 carry the BLAS LOD (24 bits are available).
`rtDebug.rchit` now masks with `0xFFFF`. The LOD indexes
`rtGeometryTable_`: 3 × `RtGeometryEntry {vertexAddr, indexAddr}`, RT
set 0 binding 2, written once. The GLSL side declares the addresses as
`uvec2` and casts with `GL_EXT_buffer_reference_uvec2`, so the shader
needs no `shaderInt64`. It reads vertices as a flat `float[]` (stride
8 floats = `sizeof(Vertex)`), which sidesteps vec3 alignment rules. The
mesh buffers already had `STORAGE_BUFFER_BIT` from Phase 24.

**N miss shaders, per-pipeline push size.**
`VulkanRayTracingPipeline::create()` now takes a list of miss shaders
and a push-constant size. Every SBT record is padded to
`shaderGroupBaseAlignment`, which also serves as the miss stride. The
shadow pipeline's `RtShadowPush {invView, invProj, lightDir}` is 144
bytes, above the 128 every implementation guarantees. The pipeline is
created only when `maxPushConstantsSize >= 144`; otherwise RT shadows
report unavailable (`rtShadowsAvailable()`) and the UI greys the option
out. The light direction travels in the push constant because the RT set
has no `SceneData` binding.

**RT image always exists → IBL set binding 3.** Every lit fragment
shader already binds `IBLDescriptor` as set 1, so the RT image became
its binding 3 (`rtShadowImage`) instead of adding a new set to the
graphics pipelines. Because that binding must always be valid, the RT
image is now created in `initEnvironment()` even without RT (it needs no
RT extension). `resizeSceneTarget()` recreates it unconditionally and
calls `IBLDescriptor::updateRtImage()`; skipping that would leave set 1
pointing at a destroyed view after a viewport resize. Without RT it just
stays cleared and is never read (w = 0).

**Both RT views on.** The RT pass runs when RT Debug *or* RT shadows is
on. If shadows are active, the shadow pipeline is bound, because raster
must never read debug colors as visibility. The RT Debug window then
shows the shadow buffer with a caption (R = lit, G = distance). G
saturates above 1 in that display, so it reads as yellow (lit) / green
(occluded) / red (sky).

**Look.** Shadows land where the shadow map puts them, but with hard
edges. RT also shows self-shadowing (brow over the eye sockets, faces
occluded by a diagonal neighbour two rows up) that the shadow map's
slope bias + 3×3 PCF hides. The light-facing test uses the smooth
normal, and the shadow ray starts from a terminator-corrected origin (see
"Shadow terminator" above), so the lit/unlit boundary no longer follows
triangle facets. Soft shadows (area light / multiple samples + denoise)
are deferred to Phase 27's denoiser.

**Cost.** "Ray Tracing" GPU timestamp in RT-shadows mode: **0.15–0.17
ms** (RTX 5070 Ti, ~904×684 viewport; includes the TLAS rebuild and 2
rays/pixel), against ~0.145 ms for the 1-ray RT Debug view.
