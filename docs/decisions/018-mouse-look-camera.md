# §18. Camera look control: QE + arrow keys replaced with mouse-look

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§17](017-projectile-ubo.md) · next: [§19](019-pbr-cook-torrance.md)

**Decision:** `Camera::processInput()` originally used `Q`/`E` for
vertical movement and the 4 arrow keys for yaw/pitch, in addition to
`WASD` for horizontal movement — 6 keys total for look + vertical
movement. These were removed and replaced with mouse-look: yaw/pitch are
now driven by `glfwGetCursorPos()` deltas, sampled once per frame inside
`processInput()` itself (no new public method or call-site change
needed in `Application::mainLoop()`). `WASD` horizontal movement is
unchanged; vertical movement (`Q`/`E`) was removed outright rather than
rebound, since nothing else in the scene requires flying up/down and the
grid/projectile are both reachable by moving forward/back/strafe alone.

**Why this needed `GLFW_CURSOR_DISABLED`, not just reading cursor
position:** `glfwGetCursorPos()` in the default `GLFW_CURSOR_NORMAL`
mode reports a position clamped to the window's client area — the mouse
hits the screen edge and stops registering further movement in that
direction, which breaks a continuous look-around control. Setting
`glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED)` once in
`Application::init()` hides the cursor and makes GLFW report an
unbounded virtual position instead, which is what every FPS-style
mouse-look implementation relies on.

**Why this doesn't fight ImGui:** Checked directly in the vendored
`third_party/imgui/backends/imgui_impl_glfw.cpp` —
`ImGui_ImplGlfw_UpdateMouseCursor()` explicitly early-returns when
`glfwGetInputMode(window, GLFW_CURSOR) == GLFW_CURSOR_DISABLED`, so
ImGui's backend never tries to re-enable the cursor out from under the
camera. Mouse *buttons* are unaffected by cursor visibility mode either
way, so the projectile's left-click fire trigger (§17) keeps working
unchanged.

**First-frame jump, avoided:** `lastMouseX_`/`lastMouseY_` start
uninitialized relative to wherever the OS cursor happened to be when the
window gained focus; without a guard, the very first frame's delta would
be a large (effectively random) jump. A `firstMouseSample_` flag makes
the first call just record the current position with no yaw/pitch
change, matching the same "suppress bogus first delta" pattern
`Application::mainLoop()` already uses for click edge-detection (§17).

**Interview-relevant:** *"Why not just clamp cursor position instead of
disabling it?"* — clamping still hits the window edge and stops
registering motion past it; disabling the cursor gives GLFW's unbounded
virtual-position mode, which is the actual mechanism (not a workaround)
every mouse-look camera depends on.

**Addendum — Ctrl toggles the cursor back on for UI adjustment:** once
the ImGui "GPU Culling Stats" and "Lighting" windows had actual controls
worth dragging/resizing (§19's sliders), `GLFW_CURSOR_DISABLED` became a
problem: GLFW's unbounded virtual position in that mode doesn't
correspond to real screen coordinates, so ImGui can't hit-test against
it — the debug windows were effectively unclickable while mouse-look was
active. Fix: `Camera::processInput()` now polls Ctrl each frame and
toggles `GLFW_CURSOR_NORMAL`/`GLFW_CURSOR_DISABLED` on the actual
transition (not every frame), and returns early — skipping yaw/pitch
entirely — while the cursor is shown, so moving the mouse to click a
slider doesn't also spin the camera. The same `firstMouseSample_` guard
already in place (see above) is re-armed on the transition back to
`DISABLED`, so releasing Ctrl doesn't reintroduce the first-frame-jump
problem this section was originally about.

**Also added: Esc to quit** (`Application::mainLoop()`, alongside the
existing `glfwWindowShouldClose` check) — unrelated to the cursor
mechanism above, just a normal quality-of-life addition once the window
had no title-bar close affordance reason to reach for during testing.
