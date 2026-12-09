# §5. Explicit memory barrier between compute write and graphics read

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§4](004-compute-graphics-stages.md) · next: [§6](006-sphere-frustum-test.md)

**Decision:** A `VkMemoryBarrier` with `srcAccessMask = SHADER_WRITE_BIT`
and `dstAccessMask = VERTEX_ATTRIBUTE_READ_BIT | INDIRECT_COMMAND_READ_BIT`
sits between `executeCompute()` and `vkCmdBeginRenderPass`, with stage
masks `COMPUTE_SHADER_BIT → VERTEX_INPUT_BIT | DRAW_INDIRECT_BIT`.

**Why:** Without it, nothing guarantees the GPU finishes writing
`visibleInstanceBuffer` and `indirectDrawBuffer` before the graphics
pipeline starts reading them — Vulkan does not implicitly order
operations across pipeline stages just because they were recorded in
sequence in the command buffer. This is the textbook race condition the
Vulkan synchronization model exists to prevent.

**Interview-relevant:** *"What happens if you skip this barrier?"* —
undefined/stale data: the graphics pipeline might read a partially
written or last-frame's `instanceCount`, producing flickering or
incorrect culling that's nondeterministic and very hard to repro.
