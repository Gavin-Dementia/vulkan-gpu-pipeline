#pragma once

#include <vulkan/vulkan.h>
#include <glm/glm.hpp>

#include "vulkan/buffer/VulkanBuffer.h"

class VulkanDevice;

// Raygen push constant - camera only. 128 bytes, exactly the
// maxPushConstantsSize every Vulkan implementation guarantees.
struct RtCameraPush
{
    glm::mat4 invView;
    glm::mat4 invProj;
};

// Phase 24 - a ray tracing pipeline with one raygen, one miss and one
// triangle hit group (closest-hit only), plus its shader binding table.
//
// SBT layout (one HOST_VISIBLE|HOST_COHERENT buffer, base address aligned
// to shaderGroupBaseAlignment):
//   [raygen region][miss region][hit region]
// each region starts on shaderGroupBaseAlignment; each record is the
// shader group handle padded to shaderGroupHandleAlignment.
class VulkanRayTracingPipeline
{
public:
    void create(const VulkanDevice& device, VkDescriptorSetLayout setLayout,
                const char* rgenPath, const char* rmissPath, const char* rchitPath);

    // Caller binds the pipeline + set 0 and pushes RtCameraPush first.
    void traceRays(VkCommandBuffer cmd, uint32_t width, uint32_t height) const;

    void destroy(const VulkanDevice& device);

    VkPipeline       get()    const { return pipeline_; }
    VkPipelineLayout layout() const { return layout_; }

private:
    const VulkanDevice* device_ = nullptr;

    VkPipeline       pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_   = VK_NULL_HANDLE;

    VulkanBuffer sbtBuffer_;
    VkStridedDeviceAddressRegionKHR raygenRegion_{};
    VkStridedDeviceAddressRegionKHR missRegion_{};
    VkStridedDeviceAddressRegionKHR hitRegion_{};
    VkStridedDeviceAddressRegionKHR callableRegion_{};   // unused, stays empty
};
