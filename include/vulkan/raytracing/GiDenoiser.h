#pragma once

#include <cstdint>
#include <vulkan/vulkan.h>

#include "vulkan/raytracing/VulkanRtImage.h"
#include "vulkan/pipeline/VulkanComputePipeline.h"

class VulkanDevice;

// Phase 27 - what the "Lighting" window's denoise controls choose.
// view: 0 Final, 1 Temporal only, 2 Raw, 3 History length, 4 Variance.
struct GiDenoiseSettings
{
    bool enabled    = true;
    int  view       = 0;
    int  iterations = 5;
};

// Phase 27 - RT GI denoiser (docs/superpowers/specs/2026-12-20-rt-gi-denoise-design.md).
// Owns the raw GI image rtGI.rgen writes (RT set binding 3) and the
// compute chain that turns it into giOut (RayTracingResources::giImage(),
// IBL set binding 4). Created only with RT (RayTracingResources::create()).
//
// Every image here is a storage image shared by both frame slots and kept
// in GENERAL layout; giOut is transitioned by the caller
// (FrameRenderer::recordRayTracingPass()) around record().
class GiDenoiser
{
public:
    void create(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                uint32_t width, uint32_t height, const VulkanRtImage& giOut);
    // Resize: images and descriptor sets are rebuilt at the new size, and
    // history is reset.
    void recreate(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                  uint32_t width, uint32_t height, const VulkanRtImage& giOut);
    void destroy(VkDevice device);

    VulkanRtImage& raw() { return raw_; }

    // Records the denoise chain. Expects raw() written by the RT pass
    // (GENERAL, made visible here) and giOut in GENERAL; leaves giOut in
    // GENERAL with the compute writes done.
    void record(VkCommandBuffer cmd, uint64_t frameCounter, const GiDenoiseSettings& settings);

    void requestReset() { resetPending_ = true; }

private:
    void createImages(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                      uint32_t width, uint32_t height);
    void destroyImages(VkDevice device);
    void createSets(VkDevice device, const VulkanRtImage& giOut);

    VulkanRtImage raw_;          // RGBA16F: rgb noisy irradiance, a = primary t

    VkDescriptorPool      pool_          = VK_NULL_HANDLE;
    VkDescriptorSetLayout resolveLayout_ = VK_NULL_HANDLE;
    VkDescriptorSet       resolveSet_    = VK_NULL_HANDLE;
    VulkanComputePipeline resolvePipe_;

    VkExtent2D extent_{};
    bool       resetPending_ = true;
};
