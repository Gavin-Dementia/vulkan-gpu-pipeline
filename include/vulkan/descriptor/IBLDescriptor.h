#pragma once
#include <vulkan/vulkan.h>

// The main graphics pipeline's set 1 - ambient-lighting data, shared
// globally by every material rather than living in the per-object set 0
// (VulkanDescriptor). 3 bindings: irradiance cubemap (diffuse, IBL
// Milestone 2), prefiltered specular cubemap + BRDF LUT (specular, IBL
// Milestone 3) - see docs/TECHNICAL_NOTES.md §34/§35. Replaces the
// single-binding CubeSamplerDescriptor M2 used here; CubeSamplerDescriptor
// itself is untouched and keeps its other uses (skybox draw, bake-pass
// inputs) unchanged.
//
// Phase 25 adds binding 3: the RT output image (VulkanRtImage), read by
// pbr.glsl's sceneShadow() via texelFetch when RT shadows are on. It
// lives in this globally-bound set because every lit fragment shader
// already binds set 1; the RT image is created even without RT support
// so this binding is always valid.
//
// Phase 26 adds binding 4: the RT GI image (rgb = one-bounce indirect
// irradiance, a = primary hit distance), read by pbr.glsl's
// sceneIrradiance(). Also always allocated, for the same reason.
class IBLDescriptor
{
public:
    void create(
        VkDevice device,
        VkImageView irradianceCubeView, VkSampler irradianceSampler,
        VkImageView prefilteredCubeView, VkSampler prefilteredSampler,
        VkImageView brdfLutView, VkSampler brdfLutSampler,
        VkImageView rtImageView, VkSampler rtImageSampler,
        VkImageView rtGiView, VkSampler rtGiSampler
    );

    // Rewrites bindings 3 and 4 after the RT images are recreated
    // (scene-target resize). Caller guarantees the set isn't in use
    // (vkDeviceWaitIdle).
    void updateRtImages(VkDevice device,
                        VkImageView rtImageView, VkSampler rtImageSampler,
                        VkImageView rtGiView, VkSampler rtGiSampler);

    void destroy(VkDevice device);

    VkDescriptorSetLayout layout() const { return layout_; }
    VkDescriptorSet       set()    const { return set_; }

private:
    VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
    VkDescriptorPool      pool_   = VK_NULL_HANDLE;
    VkDescriptorSet       set_    = VK_NULL_HANDLE;
};
