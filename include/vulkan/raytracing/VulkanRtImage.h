#pragma once

#include <vulkan/vulkan.h>

class VulkanDevice;

// Phase 24 - the ray tracing pass's output image: written by raygen as a
// storage image (GENERAL layout), then sampled (ImGui "RT Debug" window
// now, triangle.frag from Phase 25 on). R16G16B16A16_SFLOAT so Phase 26
// can write HDR irradiance into the same class.
//
// create() clears it to black and leaves it in SHADER_READ_ONLY_OPTIMAL,
// so it's always valid to sample - even on frames where the RT pass is
// toggled off and never writes it. The RT pass itself transitions
// SHADER_READ_ONLY -> GENERAL -> SHADER_READ_ONLY every frame it runs.
class VulkanRtImage
{
public:
    static constexpr VkFormat kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;

    // Phase 27 - format is a parameter so the denoiser can use RGBA32F for
    // its surface/motion images (a base storage format, like RGBA16F).
    void create(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                uint32_t width, uint32_t height, VkFormat format = kFormat);
    void destroy(VkDevice device);

    VkImage     image()   const { return image_; }
    VkImageView view()    const { return view_; }
    VkSampler   sampler() const { return sampler_; }
    VkExtent2D  extent()  const { return extent_; }

private:
    VkImage        image_   = VK_NULL_HANDLE;
    VkDeviceMemory memory_  = VK_NULL_HANDLE;
    VkImageView    view_    = VK_NULL_HANDLE;
    VkSampler      sampler_ = VK_NULL_HANDLE;
    VkExtent2D     extent_{};
};
