# §14. ImGui's descriptor pool requirements aren't the same as the app's

> Decision log entry. [index](../TECHNICAL_NOTES.md) · previous: [§13](013-texture-pipeline.md) · next: [§15](015-lod-per-lod-compaction.md)

**Decision:** `ImGuiLayer` allocates and owns its own `VkDescriptorPool`,
entirely separate from the pools used by `VulkanDescriptor` (graphics)
and `ComputeDescriptor` (compute).
 
**Why:** ImGui's Vulkan backend manages descriptor sets internally for
font textures and any images it renders (e.g. font atlas, future custom
texture widgets), and it expects to own a pool sized for its own
descriptor type needs — not to share the application's pool, which has
no reason to know what ImGui needs internally.
 
**Bug found here:** The pool was initially sized with only
`VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER`, which produced (non-fatal,
but real) validation warnings — `vkAllocateDescriptorSets(): ... binding
0 was created with VK_DESCRIPTOR_TYPE_SAMPLER but VkDescriptorPool ...
was not created with any VkDescriptorPoolSize::type with
VK_DESCRIPTOR_TYPE_SAMPLER`. ImGui's internal layouts use `SAMPLER` and
`SAMPLED_IMAGE` as separate descriptor types in addition to (or instead
of, in certain code paths) the combined type. Fixed by declaring three
separate `VkDescriptorPoolSize` entries (`SAMPLER`, `SAMPLED_IMAGE`,
`COMBINED_IMAGE_SAMPLER`) rather than assuming one combined-type entry
would cover everything ImGui's backend might request.
 
**Pattern this reinforces:** Same lesson as #6 in the bugs table ([`bugs.md`](bugs.md)) —
a descriptor pool's size list is a literal enumeration of what it can
hand out, not something the pool infers from a single "this is roughly
what I need" entry. This is the second time in the project this exact
mistake surfaced (first in `ComputeDescriptor`, now in `ImGuiLayer`),
which says more about how easy the mistake is to make than about either
specific instance — worth treating "did I declare a `VkDescriptorPoolSize`
for *every* `VkDescriptorType` the corresponding layout uses" as a
standing checklist item whenever wiring up a new descriptor set, not
just something to debug into existence after a warning appears.
