#include "vulkan/context/ShadowResources.h"

void ShadowResources::createMap(VkPhysicalDevice physical, VkDevice device)
{
    map_.create(physical, device);
}

void ShadowResources::createPass(VkDevice device)
{
    renderPass_.createDepthOnly(device, VulkanShadowMap::FORMAT);

    framebuffer_.createDepthOnly(
        device,
        renderPass_.get(),
        map_.view(),
        map_.extent()
    );

    pipeline_.create(
        device,
        map_.extent(),
        renderPass_.get()
    );
}

// Same order VulkanContext::cleanup() used before the split.
void ShadowResources::destroy(VkDevice device)
{
    pipeline_.destroy(device);
    framebuffer_.destroy(device);
    renderPass_.destroy(device);
    map_.destroy(device);
}
