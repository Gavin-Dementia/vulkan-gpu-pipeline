#pragma once
#include <vulkan/vulkan.h>
#include <array>

class ComputeDescriptor
{
public:  
    void create(
        VkDevice device,
        VkBuffer objectBuffer,
        std::array<VkBuffer, 3> visibleInstanceBuffers,
        std::array<VkBuffer, 3> indirectDrawBuffers,
        // Phase 23 M2 (docs/planning/roadmap.md) - "special"-material sibling
        // buffer pairs, same shapes/sizes as the two arrays above.
        std::array<VkBuffer, 3> visibleInstanceBuffersSpecial,
        std::array<VkBuffer, 3> indirectDrawBuffersSpecial,
        VkBuffer frustumBuffer,
        // Shadow pass's light-frustum-culled instance set - see
        // docs/architecture/overview.md's "Shadow mapping" module notes.
        VkBuffer shadowVisibleInstanceBuffer,
        VkBuffer shadowIndirectDrawBuffer,
        VkBuffer lightFrustumBuffer,
        // Hierarchical culling (coarse pass) - see docs/architecture/overview.md, "Culling and LOD".
        VkBuffer clusterBuffer,
        VkBuffer clusterVisibleCameraBuffer,
        VkBuffer clusterVisibleLightBuffer,
        VkDeviceSize objectSize,
        VkDeviceSize visibleInstanceSize,
        VkDeviceSize indirectDrawSize,
        VkDeviceSize frustumSize,
        VkDeviceSize clusterBufferSize,
        VkDeviceSize clusterVisibleSize
    );
  
    void destroy(VkDevice device);

    VkDescriptorSetLayout layout() const { return layout_; }
    VkDescriptorSet       set()    const { return set_; }

private:
    VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
    VkDescriptorPool      pool_   = VK_NULL_HANDLE;
    VkDescriptorSet       set_    = VK_NULL_HANDLE;
};

