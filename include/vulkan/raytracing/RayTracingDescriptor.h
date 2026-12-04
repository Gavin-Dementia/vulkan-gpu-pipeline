#pragma once

#include <vulkan/vulkan.h>
#include <array>

// Phase 25 - device addresses of one LOD's vertex/index buffers, read by
// rtShadow.rchit through GL_EXT_buffer_reference (as uvec2 pairs, so no
// shaderInt64 is needed).
struct RtGeometryEntry
{
    VkDeviceAddress vertexAddr;
    VkDeviceAddress indexAddr;
};
static_assert(sizeof(RtGeometryEntry) == 16, "RtGeometryEntry must match the GLSL std430 layout");

// Phase 24 - the ray tracing pipeline's set 0:
//   binding 0 = TLAS (VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR)
//   binding 1 = RT output storage image (GENERAL layout)
//   binding 2 = geometry table (Phase 25, STORAGE_BUFFER, closest-hit):
//               RtGeometryEntry[3], one per LOD, indexed by
//               (gl_InstanceCustomIndexEXT >> 16) & 3
// One set per frame-in-flight slot, because the TLAS is per slot (see
// VulkanTlas). Both sets point at the same output image.
class RayTracingDescriptor
{
public:
    static constexpr uint32_t kSlots = 2;   // == VulkanTlas::kSlots

    void create(VkDevice device);
    void update(VkDevice device, uint32_t slot, VkAccelerationStructureKHR tlas, VkImageView outputView,
                VkBuffer geometryTable, VkDeviceSize geometryTableSize);
    void destroy(VkDevice device);

    VkDescriptorSetLayout layout() const { return layout_; }
    VkDescriptorSet set(uint32_t slot) const { return sets_[slot]; }

private:
    VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
    VkDescriptorPool      pool_   = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, kSlots> sets_{};
};
