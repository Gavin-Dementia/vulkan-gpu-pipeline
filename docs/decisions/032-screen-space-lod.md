# §32. LOD thresholds: from flat world-space distance to screen-space projected size

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§31](031-hierarchical-culling.md) · next: [§33](033-ibl-cubemap-sky.md)

§26 (Phase 12) made `culling.comp`'s `LOD1_DIST`/`LOD2_DIST` runtime-
tunable data instead of `const float` shader constants, but left their
*meaning* unchanged — a flat world-space distance, compared against raw
`camDist = length(center - cameraPos)`. That section's own "Not yet
done" note already named the gap: *"not derived from mesh detail or
screen-space size."* This section closes the screen-space half of that.

**Why a flat distance threshold isn't actually the right quantity.** The
thing that should decide whether an object needs its highest-detail mesh
is how large it *appears* — its projected size in pixels — not its raw
distance from the camera. Two scenes with the same distance threshold
but different vertical FOV (a wider FOV makes everything look smaller at
the same distance) or different output resolution (more pixels means the
same apparent size covers more of them) would classify the same physical
scene differently under the old metric, purely because the threshold
never accounted for either factor. A screen-space threshold is invariant
to both, which is exactly why real GPU-driven LOD systems (Nanite-style
cluster LOD, id Tech's virtual texturing/geometry systems, and most
production engines' distance-based LOD in general) use a projected-size
or "screen-space error" metric rather than raw distance.

**The math — small-angle approximation, not an exact projection.** A
bounding sphere of radius `r` at distance `d` from the camera, viewed
through a perspective projection with vertical FOV `fovY`, subtends a
half-angle of `atan(r/d)`. For the small angles this project's objects
actually subtend (grid spacing 3.0, `boundingSphereRadius_` well under
that, viewed from typical camera distances well outside contact range),
`atan(r/d) ≈ r/d` is an accurate enough approximation, and converting
that angular size to pixels against a viewport of height `H` gives:

```
screenSize (px) ≈ r * (H / (2*tan(fovY/2))) / d
                 = r * screenScale / d
```

`screenScale = H / (2*tan(fovY/2))` is a per-frame constant (H and fovY
don't change at runtime in this project — no live-resize, see "Dockable
viewport" in docs/architecture/overview.md) computed fresh each frame in
`GPUCullingPass` anyway, matching the existing "just recompute it, don't
special-case caching a value that's cheap to derive" discipline this
codebase already applies to the frustum planes themselves. `H` is
`VulkanSceneColorTarget::HEIGHT` (720) — the *offscreen scene render
target's* height, not the swapchain's or the ImGui panel's displayed
size, since that's what's actually rasterized; `fovY` is
`Camera::FOV_DEGREES`, made `public` for this (previously private) so
`FrameRenderer.cpp` can read the same single source of truth
`Camera::getProjectionMatrix()` already uses, rather than a second,
possibly-drifting copy of the FOV constant.

**No new buffer, no new binding.** `FrustumPlanes::lodDistances` was
renamed to `lodParams` and repurposed in place: `x`/`y` are now the
LOD1/LOD2 screen-size thresholds (pixels) instead of distances, and the
previously-unused `z` component now carries `screenScale`. `w` stays
unused. This keeps the struct at exactly 128 bytes (the existing
`static_assert`), so no descriptor/binding changes were needed anywhere
— `culling.comp` already had this data plumbed to it every frame, only
its *meaning* and the comparison shader-side changed.

**The inverted invariant.** `VulkanContext::lod1Distance()`/
`lod2Distance()` (and their setters, which enforced `lod2Distance_ >=
lod1Distance_`) became `lod1ScreenSize()`/`lod2ScreenSize()`, now
enforcing the *opposite* ordering: `lod1ScreenSize_ >= lod2ScreenSize_`.
This isn't an arbitrary flip — screen size is inversely related to
distance (closer = bigger on screen), so the LOD0/LOD1 boundary (which
happens at a *closer* distance than the LOD1/LOD2 boundary) now happens
at a *larger* screen-size threshold than the LOD1/LOD2 boundary. Getting
this backwards would have silently inverted the LOD selection (distant
objects rendering at full detail, near ones at the lowest), a bug that
would only show up as "why does everything look wrong now" rather than a
crash or validation error — worth calling out explicitly since it's the
easiest mistake to make porting a distance-based invariant to a
size-based one without re-deriving which direction it should go.

**Interview-relevant:** *"Why not just divide the old distance
thresholds by some FOV/resolution-dependent constant instead of
reworking the shader math?"* — because the *shape* of the relationship
is what's wrong, not just the scale. Distance and screen size aren't
linearly related (`screenSize ∝ 1/distance`), so no single constant
factor converts one threshold scheme into the other correctly across the
full range of distances objects can be at; the comparison itself has to
move from `camDist < threshold` to `screenSize > threshold`, not just
have its right-hand side rescaled.
