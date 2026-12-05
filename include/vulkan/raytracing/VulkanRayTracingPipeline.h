#pragma once

#include <vulkan/vulkan.h>
#include <glm/glm.hpp>
#include <vector>

#include "vulkan/buffer/VulkanBuffer.h"

class VulkanDevice;

// Raygen push constant - camera only. 128 bytes, exactly the
// maxPushConstantsSize every Vulkan implementation guarantees.
struct RtCameraPush
{
    glm::mat4 invView;
    glm::mat4 invProj;
};

// Phase 25 - raygen push constant for the RT shadow pipeline. 144 bytes,
// above the 128-byte guaranteed minimum, so VulkanContext only creates
// that pipeline when maxPushConstantsSize allows it.
struct RtShadowPush
{
    glm::mat4 invView;
    glm::mat4 invProj;
    glm::vec4 lightDir;   // xyz = direction the light travels (scene.lightDirection)
};
static_assert(sizeof(RtShadowPush) == 144, "RtShadowPush must stay 144 bytes");

// Phase 26 - raygen push constant for the one-bounce GI pipeline
// (rtGI.rgen). 192 bytes; same maxPushConstantsSize check as above.
struct RtGiPush
{
    glm::mat4  invView;
    glm::mat4  invProj;
    glm::vec4  lightDir;      // xyz = direction the light travels
    glm::vec4  sunRadiance;   // rgb = lightColor * lightIntensity
    glm::vec4  groundAlbedo;  // rgb = VulkanContext::groundAlbedo() (material slot 3)
    glm::uvec4 params;        // x = frame index (RNG seed), y = rays per pixel
};
static_assert(sizeof(RtGiPush) == 192, "RtGiPush must stay 192 bytes");

// Phase 24 - a ray tracing pipeline with one raygen, N miss shaders
// (Phase 25: the shadow pipeline needs a second one for the occlusion
// ray) and one triangle hit group (closest-hit only), plus its shader
// binding table.
//
// SBT layout (one HOST_VISIBLE|HOST_COHERENT buffer, base address aligned
// to shaderGroupBaseAlignment):
//   [raygen region][miss region: N records][hit region]
// each region starts on shaderGroupBaseAlignment; each record occupies
// regionSize bytes (the handle padded up to shaderGroupBaseAlignment, a
// multiple of shaderGroupHandleAlignment), which is also the miss stride.
class VulkanRayTracingPipeline
{
public:
    // missPaths[i] is miss index i in traceRayEXT. pushConstantSize is
    // the RAYGEN-only push range (sizeof(RtCameraPush) / sizeof(RtShadowPush)).
    void create(const VulkanDevice& device, VkDescriptorSetLayout setLayout,
                const char* rgenPath, const std::vector<const char*>& missPaths,
                const char* rchitPath, uint32_t pushConstantSize);

    // Caller binds the pipeline + set 0 and pushes its push constant first.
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
