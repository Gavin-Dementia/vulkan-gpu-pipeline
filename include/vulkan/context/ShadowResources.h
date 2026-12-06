#pragma once

#include <vulkan/vulkan.h>
#include "vulkan/renderpass/VulkanShadowMap.h"
#include "vulkan/renderpass/VulkanRenderPass.h"
#include "vulkan/renderpass/VulkanFramebuffer.h"
#include "vulkan/pipeline/VulkanShadowPipeline.h"

// Shadow mapping resources (VulkanContext split step 3 - see
// docs/TECHNICAL_NOTES.md section 51): the depth-only shadow map
// image/view/sampler, its depth-only render pass and fixed-size
// framebuffer, and the shadow pipeline. Owned by VulkanContext
// (VulkanContext::shadow()); lightViewProj() stays there because it reads
// the scene, not these resources.
//
// Two-phase creation, matching initCore()'s order: createMap() runs
// before descriptor_/projectileDescriptor_ are created (both bind the
// map at binding 3), createPass() runs later, alongside the main
// pipeline/framebuffer.
class ShadowResources
{
public:
    void createMap(VkPhysicalDevice physical, VkDevice device);
    void createPass(VkDevice device);
    void destroy(VkDevice device);

    VulkanShadowMap&      map()         { return map_; }
    VulkanRenderPass&     renderPass()  { return renderPass_; }
    VulkanFramebuffer&    framebuffer() { return framebuffer_; }
    VulkanShadowPipeline& pipeline()    { return pipeline_; }

private:
    VulkanShadowMap       map_;
    VulkanRenderPass      renderPass_;
    VulkanFramebuffer     framebuffer_;
    VulkanShadowPipeline  pipeline_;
};
