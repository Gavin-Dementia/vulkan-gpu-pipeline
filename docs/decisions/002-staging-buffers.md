# §2. Staging buffer for all GPU-resident data

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§1](001-framegraph-dag.md) · next: [§3](003-ubo-host-visible.md)

**Decision:** Every buffer that the GPU reads repeatedly (vertex, index,
instance) is uploaded via a `HOST_VISIBLE` staging buffer, then copied
once into a `DEVICE_LOCAL` buffer via `vkCmdCopyBuffer`, after which the
staging buffer is destroyed.

**Why:** `HOST_VISIBLE` memory is reachable by the CPU but lives in system
RAM from the GPU's perspective — every read during rendering pays a
bandwidth penalty. `DEVICE_LOCAL` memory lives in VRAM, an order of
magnitude faster to read. Since vertex/index/instance data is read once
per draw call per frame (potentially 60+ times/second), the one-time cost
of staging is recovered immediately. Uniform data (the MVP matrix) is the
deliberate exception — see #3.

**Pattern reused for:** `VertexBuffer`, `IndexBuffer`, `InstanceBuffer` —
all three are near-identical wrappers around `VulkanBuffer::create()` +
a one-shot `vkCmdCopyBuffer` transfer, differing only in the
`VkBufferUsageFlags` passed in (`VERTEX_BUFFER_BIT`, `INDEX_BUFFER_BIT`,
etc.).

**Interview-relevant:** *"Why not just use one HOST_VISIBLE buffer for
everything?"* — because the GPU would pay the slow-path memory cost on
every vertex fetch, every frame. One slow upload now buys many fast reads
later.
