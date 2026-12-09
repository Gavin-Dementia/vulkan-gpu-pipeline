# §17. Mouse-fired projectile needs its own UBO and descriptor set

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§16](016-mesh-recentering-bounds.md) · next: [§18](018-mouse-look-camera.md)

**Decision:** The first interactive feature — a single object the player
aims (via the existing keyboard-controlled camera) and fires with a
left-click, flying in a straight line at constant speed — reuses LOD2's
existing vertex/index buffers (no new asset), but gets its **own**
`UniformBuffer` and `VulkanDescriptor`, separate from the grid's.

**Why a second UBO is required, not just cleaner:** `VulkanBuffer::upload()`
(and `UniformBuffer::update()`, which calls it) writes into persistently
mapped host memory (§ "persistently map HOST_VISIBLE buffers" commit) at
command-*recording* time — but the GPU reads that memory at command-
*execution* time, after the command buffer is submitted. If the grid's
draws and the projectile's draw shared one UBO, `GeometryPass`'s lambda
would call `update()` twice per frame (once per model matrix) while
recording draw calls that reference the *same* buffer — by the time the
GPU actually executes those draws, the buffer holds whichever value was
written *last* in recording order, not whichever value was current when
each draw call was recorded. Both draws would silently end up using the
same (wrong, for one of them) model matrix. There is no per-draw
snapshot of a single mutable UBO — this is the same record-vs-execute
distinction as §11's `vkCmdDispatch` bug, applied to descriptor data
instead of a readback.

**Why this is safe to do as a second, independently-created
`VulkanDescriptor`:** Verified directly against `VulkanDescriptor::create()`
— each instance builds its own `VkDescriptorPool`/`VkDescriptorSetLayout`/
`VkDescriptorSet` from scratch, so a second instance doesn't collide with
or share state with the grid's. Vulkan's pipeline-layout-compatibility
rule (used when binding a descriptor set against `pipeline_.getLayout()`)
only requires the two layouts have *identical binding structure* (same
binding indices, descriptor types, counts, stage flags) — not the same
`VkDescriptorSetLayout` handle — so a structurally-identical second
descriptor set is valid to bind against the one shared pipeline.

**Reused, not duplicated:** The projectile's world position is carried
entirely through a new 1-entry instance buffer (binding 1), reusing the
exact same model-is-rotation + instance-is-translation split the vertex
shader already does for the grid (`worldPos = (ubo.model * position).xyz
+ inInstancePos.xyz`) — its model matrix is just `mat4(1.0f)` (no spin).
Mouse input is polled (`glfwGetMouseButton`) from `Application::mainLoop`
rather than a registered GLFW callback, because ImGui already installs
its own mouse callbacks (`install_callbacks=true` in `ImGuiLayer::init`)
— a second registered callback would replace ImGui's rather than compose
with it. Clicks are also gated on `!ImGui::GetIO().WantCaptureMouse` so
clicking the debug overlay doesn't also fire a shot.

**Deliberately out of scope for this milestone:** collision detection
against the 343-instance grid and any "scatter" reaction. The projectile
just flies in a straight line and expires after a fixed lifetime
(`Projectile::kMaxLifetime`). `Projectile::position()` is the one value
a future milestone needs to read each frame to test against the grid.

**Interview-relevant:** *"Why does a single extra object need a whole
second UBO and descriptor set instead of just calling `update()` twice
before each draw?"* — because both `update()` calls happen at record
time, but both draws read the buffer at execute time; recording order
has no effect on which model matrix "belongs" to which draw once they're
both reading from the same memory location.
