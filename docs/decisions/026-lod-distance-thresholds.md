# §26. LOD distance thresholds: piggyback on the existing FrustumData upload, not a new buffer

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§25](025-texture-pbr-materials.md) · next: [§27](027-click-to-fire-after-ctrl.md)

**Decision:** `culling.comp`'s `LOD1_DIST`/`LOD2_DIST` (§15) were `const
float` shader constants - closing that "Not yet done" item meant making
them runtime-tunable. Added a 4th field, `lodDistances` (`vec2` worth of
data in a `vec4` slot for alignment), to the existing `FrustumPlanes`/
`FrustumData` struct that already gets uploaded to the GPU every frame
in `GPUCullingPass`, rather than a new UBO or a new compute descriptor
binding.

**Why extend an existing buffer instead of adding a new one:** the
frustum data is already re-uploaded every frame (camera moves every
frame, so it has to be), and the LOD thresholds only need to change when
a user drags a slider - piggybacking costs one `vec4` of upload bandwidth
that was going to happen anyway, versus a whole new `VkBuffer` +
`VkDescriptorSetLayoutBinding` + pool size entry + `vkUpdateDescriptorSets`
call for two floats. `ComputeDescriptor` and `culling.comp`'s binding
count stay unchanged (8 bindings) - only the `FrustumData` block's byte
size grows, from 112 to 128 bytes, and `frustumSize = sizeof(FrustumPlanes)`
in `initCullingResources()` already computes that size dynamically, so
the buffer and the descriptor's bound range both pick up the change with
no hardcoded byte count to update.

**Why the setters enforce `lod2Distance_ >= lod1Distance_` instead of
trusting the ImGui call site:** `culling.comp`'s bucketing is an
if/else-if chain (`camDist < LOD1 → LOD0`, `camDist < LOD2 → LOD1`, else
→ LOD2), which silently produces a confusing result if the thresholds
cross - an instance between the (now-inverted) LOD2 and LOD1 values would
still pass the first check and get bucketed into LOD0. Rather than
relying on the ImGui slider code to never let that happen,
`VulkanContext::setLod1Distance()`/`setLod2Distance()` clamp the
invariant themselves, so any future caller (not just the one ImGui window
today) can't produce the broken state.

**Verification:** dragged `LOD1 Distance` in the "GPU Culling Stats"
window up past 25 (the default camera's distance from the grid) and
watched every instance reclassify to LOD0 live, with the visible mesh
detail changing across the whole grid in the same frame - the same
"verify experimentally, don't just trust the math" instinct as the
`sin(time)` oscillation test in §7.
