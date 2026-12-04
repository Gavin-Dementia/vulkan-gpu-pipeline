#pragma once

#include <vulkan/vulkan.h>
#include <array>

// Phase 24 - the ray tracing pipeline's set 0:
//   binding 0 = TLAS (VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR)
//   binding 1 = RT output storage image (GENERAL layout)
// One set per frame-in-flight slot, because the TLAS is per slot (see
// VulkanTlas). Both sets point at the same output image.
class RayTracingDescriptor
{
public:
    static constexpr uint32_t kSlots = 2;   // == VulkanTlas::kSlots

    void create(VkDevice device);
    void update(VkDevice device, uint32_t slot, VkAccelerationStructureKHR tlas, VkImageView outputView);
    void destroy(VkDevice device);

    VkDescriptorSetLayout layout() const { return layout_; }
    VkDescriptorSet set(uint32_t slot) const { return sets_[slot]; }

private:
    VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
    VkDescriptorPool      pool_   = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, kSlots> sets_{};
};
