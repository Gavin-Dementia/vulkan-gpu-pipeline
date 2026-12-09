# §24. Dockable ImGui viewport: why not Qt, and why fixed-resolution

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§23](023-gpu-timestamps.md) · next: [§25](025-texture-pbr-materials.md)

**Decision:** The 3 debug windows used to be plain `ImGui::Begin()` calls
with no assigned position, cascading over the top-left corner of the
window and on top of the rendered grid. Reworked so the 3D scene renders
into an offscreen target and is displayed inside a dockable ImGui
"Viewport" panel, with the debug windows docked beside it instead of
overlapping it — a real editor-style layout, not just repositioned
floating windows.

**Why not just reposition the existing windows (the cheapest option):**
considered first, but it leaves the debug windows sitting on top of the
3D image regardless of where they're pinned — the 3D output still
occupies the full framebuffer underneath them. It doesn't give a real
"extra area" the way docking does.

**Why not carve out a static side region with a custom `VkViewport`
(no docking, no offscreen target):** would need the geometry pipeline's
viewport/scissor to target a sub-rectangle of the swapchain framebuffer
and `Camera`'s aspect ratio to match it — mechanically simpler than a
second render pass, but it produces a fixed, undraggable split (no true
docking/resizing/rearranging), and this codebase's pipelines already bake
viewport/scissor as static pipeline state (`VulkanPipeline.cpp`), so
"resizable" was never actually on the table without dynamic viewport
state either way. Rejected in favor of the more capable option once it
turned out not to cost meaningfully more.

**Why not Qt (the user's explicit fallback if the ImGui approach turned
out to be bloated):** researched before committing to an approach.
`QVulkanWindow` exists and can be embedded in a `QWidget` tree via
`createWindowContainer()`, but there is no existing ImGui-Vulkan-Qt
integration (`qtimgui` only supports the OpenGL widget/window backends,
not Vulkan) — building one would mean replacing GLFW's window/input
handling (mouse-look cursor capture, WASD polling, the projectile's
click-fire gating on `ImGui::GetIO().WantCaptureMouse`) and adding Qt to
a build system that currently vendors everything itself with zero
external package managers (see `docs/guides/setup.md` §6). All of that for a
capability ImGui's docking branch already provides directly.

**Why the ImGui-docking approach turned out not to be bloated:** the
exact mechanism needed — render a Vulkan image, register it with
`ImGui_ImplVulkan_AddTexture()`, display it via `ImGui::Image()` — was
already in this codebase for the Shadow Map debug preview (§22). The
sanctioned way to add a structurally different render pass to
`FrameGraph` (a new `PassStage` + `execute*()` + explicit wrapper in
`drawFrame()`) was already documented in `docs/guides/setup.md` §8 as the
template the Shadow stage set. The new offscreen target class
(`VulkanSceneColorTarget`) is a near-copy of `VulkanShadowMap` with color
usage bits instead of depth. Net new code ended up comparable to the
shadow-mapping feature (Phase 9) — an existing, already-shipped feature
of similar shape — not a new category of complexity. `third_party/imgui`
being a plain git submodule made moving to the `docking` branch a normal
commit-pointer change, not a fork/vendor operation.

**Why the offscreen scene target is fixed-resolution, not resized to
match the docked panel's pixel size:** `Camera::ASPECT_RATIO` is already
a hardcoded constant (`1280.0f/1024.0f`, comment: "fixed window size, not
resizable"), and no swapchain-recreation-on-resize code exists anywhere
in this codebase — `VulkanPipeline`'s viewport/scissor are static
pipeline state, baked in at creation, not `VK_DYNAMIC_STATE_VIEWPORT`.
Building live-resize plumbing for just the new viewport target, in a
codebase that has never needed it even for the swapchain itself, would
be solving a problem this project doesn't otherwise have. `ImGui::Image()`
scales the fixed-resolution texture to whatever size the panel ends up
being, so dragging/docking/resizing the panel still works visually — the
render resolution just doesn't increase with it. Flagged in
`docs/planning/roadmap.md`'s Open items, not treated as a defect. **Later
revisited and closed — see §36**, once this project's pipelines/render
targets had enough established "recompute fresh, don't cache" precedent
(frustum planes, `lightViewProj()`) that adding live-resize plumbing
stopped being "solving a problem this project doesn't otherwise have."

**Structural changes this required:**
- `FrameGraph::PassStage` gained a 4th value, `UI` — `GeometryPass`/
  `LightingPass`/`PostProcess` stay `Graphics` (now understood as "the
  offscreen scene pass"); `ImGuiPass` moved to `UI`, running in the
  swapchain's own render pass, which now hosts *only* UI.
- `VulkanContext::pipeline_` (the geometry pipeline) now targets the new
  `sceneRenderPass_`/`sceneColorTarget_.extent()` instead of the
  swapchain's `renderPass_`/extent — same shaders, same descriptor
  layout, just a different `VkRenderPass` handle and viewport, since both
  happen to already be `1280×720`. **Addendum:** for the first several
  commits this was actually `1280×1024` — a typo in
  `VulkanSceneColorTarget::HEIGHT`, unnoticed because nothing crashes or
  validates against it; see the bugs table ([`bugs.md`](bugs.md)) for the aspect-mismatch
  consequence and how it was caught.
- `FrameRenderer::drawFrame()` now begins two render passes where it used
  to begin one: the offscreen scene pass (`executeGraphics()`), a color
  barrier (`COLOR_ATTACHMENT_WRITE_BIT → SHADER_READ_BIT`, mirroring the
  existing depth barrier's shape from §22), then the swapchain pass
  (`executeUI()`). The 4th GPU timestamp write moved to close over both
  passes combined, keeping `graphicsMs`'s meaning ("everything after the
  shadow pass") unchanged from §23.

**Interview-relevant:** *"Why does adding a dockable viewport touch
`FrameGraph` at all instead of just being an ImGui-side change?"* —
because the 3D scene has to stop rendering directly to the swapchain and
start rendering to a sampled offscreen image instead; that's a second
render pass with different attachments, which is exactly the kind of
structurally-different pass this codebase already has a sanctioned
extension mechanism for (`PassStage` + `execute*()`), not a UI-only
change.
