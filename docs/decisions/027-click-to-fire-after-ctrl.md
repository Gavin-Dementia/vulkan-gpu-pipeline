# §27. Left-click-to-fire intermittently not registering right after releasing Ctrl

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§26](026-lod-distance-thresholds.md) · next: [§28](028-light-frustum-culling.md)

**Reported symptom:** after holding Ctrl to interact with a debug window
and releasing it, the projectile's left-click trigger wouldn't always
fire on the very next click - it usually took a large mouse-look swing
before clicking started working again. User's own diagnosis, stated up
front: suspected a conflict between the UI's hit-test region and the
cursor's own region - which turned out to be exactly right.

**Root cause:** `Camera::processInput()`'s Ctrl handling (§18 addendum)
switches `GLFW_CURSOR` between `NORMAL` (visible, for clicking ImGui) and
`DISABLED` (hidden, unbounded virtual position, for mouse-look) -
correct on its own. The missed half: `imgui_impl_glfw.cpp` does **not**
ignore mouse position while `GLFW_CURSOR_DISABLED` is active (confirmed
in its own changelog: *"2023-07-18: Inputs: Revert ignoring mouse data on
GLFW_CURSOR_DISABLED as it can be used differently. User may set
ImGuiConfigFlags_NoMouse if desired."*) - it keeps feeding the unbounded
virtual position into `io.MousePos` as if it were a real screen
coordinate, and ImGui hit-tests window rects against it every frame
regardless.

The instant Ctrl is released, GLFW's virtual position doesn't jump - it
continues from wherever it was the moment before release (this is
deliberate, see `firstMouseSample_` in §18, added specifically to avoid
a *different* jump artifact). Before Phase 11, that residual position
landing inside one of the 3 small floating debug windows was unlikely -
most of the screen wasn't an ImGui window at all. Since Phase 11's
dockable viewport, the **entire client area** is docked ImGui windows
(Viewport + the 3 debug tabs), so the residual position is almost always
still "inside some window," `WantCaptureMouse` stays stuck `true`, and
`Application.cpp`'s `!ImGui::GetIO().WantCaptureMouse` click-fire gate
(unchanged since §17) blocks the shot. Moving the mouse to look around
eventually drags the virtual position far enough to fall outside every
window's rect, at which point `WantCaptureMouse` finally clears and
clicking works again - matching "occasionally only after a big view
swing" exactly.

**Fix:** exactly what ImGui's own changelog recommends - toggle
`ImGuiConfigFlags_NoMouse` in `Application::mainLoop()`, synced to
`Camera::cursorVisible()` every single frame (not just on the Ctrl
transition, so it self-corrects regardless of frame ordering):

```cpp
if (context->camera().cursorVisible())
    io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
else
    io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
```

While the cursor is disabled (look mode), ImGui now ignores mouse input
entirely - `WantCaptureMouse` is always `false`, and the stale/unbounded
position can never be misread as "hovering a window," because ImGui
isn't looking at it at all. While Ctrl is held (cursor visible), the flag
clears and the debug windows work exactly as before.

**Why this is the right layer to fix it at, not the click-gate
condition:** a narrower fix (e.g. `!cursorVisible() || !WantCaptureMouse`
only at the fire-gate) would have patched just the reported symptom, but
left the same stale-position mechanism free to cause other, unreported
mouse-capture confusion during look mode (phantom hover highlighting,
a docked panel's drag/resize technically still being "live" from
ImGui's perspective while the user can't even see their cursor).
Disabling ImGui's mouse processing outright for the whole duration
cursor is captured is the actually-correct statement of intent: the user
cannot interact with any widget while the cursor is invisible and
captured, so ImGui shouldn't believe it can capture anything either.

**Interview-relevant:** *"Why does a UI-interaction bug only show up
after adding a dockable viewport, when the underlying cursor-mode code
was already there?"* - because the *rate* of a stale-position false
positive is a direct function of how much of the screen is covered by
ImGui windows. At 3 small floating windows the odds were low enough to
go unnoticed; at "the entire client area," they round up to "almost
every time."
