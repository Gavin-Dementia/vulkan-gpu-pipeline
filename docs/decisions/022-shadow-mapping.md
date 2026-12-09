# §22. Shadow mapping: a third render pass, and bugs that only show up geometrically

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§21](021-mutual-collision-clipping.md) · next: [§23](023-gpu-timestamps.md)

**Why shadow mapping, not the ray-sphere alternative considered first:**
`culling.comp` already computes a bounding sphere per instance every frame
(`objectBuffer_`), which made an analytic ray-vs-sphere occlusion test in
the fragment shader an appealing zero-new-render-pass option. Rejected in
favor of classic shadow mapping because sphere-approximated occluders
would give blobby, geometrically-wrong shadow edges (visibly wrong against
Suzanne's actual silhouette — horns, ears), whereas shadow mapping shadows
the real rasterized geometry. The tradeoff accepted: a second render pass,
a second pipeline, and a new descriptor binding.

**FrameGraph needed a third pass "stage", not just a third pass.**
Before this, `FrameGraph` had exactly two: `Compute` (runs outside any
render pass, `executeCompute()`) and `Graphics` (all passes sharing the
*one* render pass `FrameRenderer::drawFrame()` already begins/ends). The
shadow pass needs its own render pass (different attachment — a sampled
depth image, not the swapchain's color+depth) and its own fixed-resolution
framebuffer, so a `Graphics`-stage pass couldn't express it — it would run
inside the wrong render pass. Added `PassStage::Shadow` and
`FrameGraph::executeShadow()`, mirroring `executeCompute()`'s existing
precedent of "a stage gets its own explicit wrapper in `drawFrame()`"
rather than trying to make one `RGPass` struct carry per-pass render-pass/
framebuffer state (a real generalization, but not needed at 2→3 passes).

**`objectBuffer_` reused directly as the shadow pass's instance buffer.**
It already holds `vec4(position.xyz, radius)` per instance, re-uploaded
every frame by `updateInstanceSimulation()` (§20) — byte-identical to
`InstanceData`'s single-`vec4` layout. The shadow pass binds it straight
as its per-instance vertex input and draws all `OBJECT_COUNT` instances
unculled (no light-frustum culling — unnecessary at 343 instances). Zero
new buffer, zero compute changes — same "the shader/buffer never had a
concept of static vs. dynamic" reasoning as §20's original write-once→
per-frame pivot.

**Bug 1 — `objectBuffer_` was missing `VK_BUFFER_USAGE_VERTEX_BUFFER_BIT`.**
It was created with only `STORAGE_BUFFER_BIT` (culling.comp's SSBO
binding). Reusing it as a vertex buffer via `vkCmdBindVertexBuffers`
without also declaring that usage bit is invalid per spec regardless of
whether a given driver happens to tolerate it silently — caught by
re-reading the buffer's creation flags before assuming the reuse was
free, not by a validation-layer message actually being observed. Fixed
by OR-ing in `VK_BUFFER_USAGE_VERTEX_BUFFER_BIT` at creation.

**Bug 2 — `glm::ortho()` uses the wrong depth convention for Vulkan, and
it's *silent* for a perspective matrix but *geometrically wrong* for an
orthographic one.** This project never defines
`GLM_FORCE_DEPTH_ZERO_TO_ONE`, so every GLM projection defaults to
OpenGL's `z_ndc ∈ [-1,1]` convention, not Vulkan's `[0,1]`.
`Camera::getProjectionMatrix()` has used plain `glm::perspective()` since
Phase 3 with no apparent ill effect, which made it easy to assume
`glm::ortho()` would be equally safe for the new light-space matrix — it
is not. For a *perspective* matrix the mismatch only shifts where
`z_ndc = 0` falls to a point very close to the near plane (worked out
numerically for this project's near/far of 0.1/200: the invalid `z_ndc<0`
region is only the eye-space sliver from distance 0.1 to ≈0.2 — invisible
at any camera distance this scene actually uses). For an *orthographic*
matrix the near→far mapping is linear, so the same wrong convention
clips away the near **half** of the light's frustum outright — roughly
whichever half of the grid sits closer to the light in a given frame
would have silently failed the primitive clip test and never made it
into the shadow map at all. Fixed by calling `glm::orthoRH_ZO(...)`
directly (GLM exposes explicit-convention variants independent of the
global force-macro) instead of either changing GLM's project-wide default
or the plain `glm::ortho()`. Lesson: "it's worked fine elsewhere in this
codebase" doesn't transfer between a perspective and an orthographic use
of the same underlying convention mismatch — the failure mode is
different in kind, not just degree.

**Shadow acne on directly-lit surfaces, worse-looking from a distance.**
Milestone 2's single-tap depth comparison showed pixel-level speckling on
the grid's top layer (the layer with the least self-occlusion, so
otherwise-uniform lit patches make any noise most visible) — classic
shadow acne, confirmed by the noise being per-pixel/grainy rather than a
solid mis-shaped region (which would have pointed at the light matrix
instead). Fixed with the standard pairing: a runtime-tunable base bias
(`SceneData.shadowParams.x`, an ImGui slider — right value depends on
shadow-map resolution and scene scale, easier to find by eye than to
compute) plus 3×3 PCF (averaging 9 depth comparisons smooths single-texel
noise into a soft result and softens shadow edges as a side effect).

**Addendum — shadow silhouette desynced from the spinning mesh.** After
the acne fix, a second, unrelated symptom surfaced: shadows on grid
instances that visibly had nothing occluding them, reported as "not sure
if this is an algorithm bug or a rendering artifact." The distinguishing
signal was that this one was *coherent* (a whole stale silhouette,
tracking with how long the app had been running) rather than *noisy*
(individual speckled texels, like the acne bug) — same broad symptom
category, different mechanism, and worth telling apart before reaching
for bias/PCF again. Root cause: `shadow.vert` never applied `ubo.model`
(the grid's continuously-accumulating spin) the way `triangle.vert`
does, so the shadow map was always cast from each mesh's un-rotated rest
pose while the visible geometry spun independently — the two would only
ever agree at `spinAngle() == 0`. Fixed by giving the shadow pass's push
constant a second `mat4 model` field (`ShadowPushConstants`, now in
`VulkanShadowPipeline.h` so both the pipeline and `FrameRenderer` share
one definition — 128 bytes total, exactly Vulkan's guaranteed minimum
push-constant size) and pushing the same per-draw rotation
`GeometryPass` already computes: `spinAngle()`'s rotation for the grid,
identity for the projectile. General lesson: any per-draw transform
applied in the main pass's vertex shader (rotation, and equally scale if
this project ever adds it) has to be applied identically in *every*
other pass that transforms the same geometry — a shadow pass is a second,
independent vertex transform of the same mesh, not a derivative of the
first one, so nothing keeps them in sync automatically.
