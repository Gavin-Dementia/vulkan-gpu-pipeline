# §13. Texture pipeline: Image/ImageView/Sampler as a parallel resource model to Buffer

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§12](012-refactor-split-init.md) · next: [§14](014-imgui-descriptor-pool.md)

**Decision:** Textures are implemented as a new `VulkanTexture` class
wrapping `VkImage` + `VkDeviceMemory` + `VkImageView` + `VkSampler`,
following the same staging-buffer-then-DEVICE_LOCAL-copy pattern used
for vertex/index/instance buffers (#2), but with an additional step
neither of those needed: explicit layout transitions.
 
**Why images need layout transitions and buffers don't:** A `VkImage`
has an associated layout describing what the GPU currently expects to
do with that memory (`UNDEFINED`, `TRANSFER_DST_OPTIMAL`,
`SHADER_READ_ONLY_OPTIMAL`, etc.) — this is a real hardware concept,
since GPUs often store image data in implementation-specific tiled/
compressed-for-access-pattern formats that differ between "being
written to" and "being sampled from." A buffer has no equivalent
concept; it's just linear memory. The texture upload path is therefore:
upload pixels to a staging buffer → create the image in `UNDEFINED`
layout → transition to `TRANSFER_DST_OPTIMAL` → `vkCmdCopyBufferToImage`
→ transition again to `SHADER_READ_ONLY_OPTIMAL` before the fragment
shader is allowed to sample it. Each transition is itself a
`VkImageMemoryBarrier` recorded into a one-shot command buffer — the
same submit/wait/free pattern already established for buffer-to-buffer
copies, just with an image-specific barrier instead of a
`vkCmdCopyBuffer`.
 
**Format choice:** `VK_FORMAT_R8G8B8A8_SRGB` — sRGB because texture
source images (PNGs of real photos/art) are typically authored in sRGB
color space, and sampling them as sRGB tells the GPU to convert to
linear space automatically before the fragment shader sees the value,
which avoids the (very common beginner) "everything looks washed out
or too dark" bug from doing lighting math on raw gamma-encoded values.
