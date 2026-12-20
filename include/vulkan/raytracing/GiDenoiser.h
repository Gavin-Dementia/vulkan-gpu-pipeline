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

    VulkanRtImage& raw()        { return raw_; }
    VulkanRtImage& surface()    { return surface_; }   // RT binding 7
    VulkanRtImage& motion()     { return motion_; }    // RT binding 8
    // "RT GI" window image for the History length / Variance views.
    // SHADER_READ_ONLY outside record().
    VulkanRtImage& debugImage() { return debug_; }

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

    void initLayouts(VkCommandBuffer cmd);

    // Written by rtGI.rgen every frame (FrameRenderer transitions them
    // UNDEFINED -> GENERAL before the trace).
    VulkanRtImage raw_;          // RGBA16F: rgb noisy irradiance, a = primary t
    VulkanRtImage surface_;      // RGBA32F: oct normal xy, t (0 = miss), id bits
    VulkanRtImage motion_;       // RGBA32F: prev pixel xy, prev distance, valid
    // Persistent (GENERAL from the first record() on); [2] = ping-pong by
    // frame parity, not by frame slot.
    VulkanRtImage surfaceHist_[2];   // RGBA32F, copy of surface_
    VulkanRtImage history_[2];       // RGBA16F: rgb, a = history length
    VulkanRtImage moments_[2];       // RGBA16F: r = E[L], g = E[L^2]
    VulkanRtImage temporal_;         // RGBA16F: rgb, a = luminance variance
    VulkanRtImage atrous_[2];        // RGBA16F: rgb, a = variance; a-trous ping-pong
    VulkanRtImage debug_;            // RGBA16F, see debugImage()

    VkDescriptorPool      pool_           = VK_NULL_HANDLE;
    VkDescriptorSetLayout temporalLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout atrousLayout_   = VK_NULL_HANDLE;
    VkDescriptorSetLayout resolveLayout_  = VK_NULL_HANDLE;
    VkDescriptorSet       temporalSet_[2] = {};
    // [parity][k]: k 0 = temporal -> atrous[0] (iteration 0, also writes
    // history[parity]), 1 = atrous[0] -> atrous[1], 2 = atrous[1] -> atrous[0].
    VkDescriptorSet       atrousSet_[2][3] = {};
    // [parity][f]: Final reads atrous[f], the last iteration's output.
    VkDescriptorSet       resolveSet_[2][2] = {};
    VulkanComputePipeline temporalPipe_;
    VulkanComputePipeline atrousPipe_;
    VulkanComputePipeline resolvePipe_;

    VkExtent2D extent_{};
    bool       resetPending_ = true;
    bool       layoutsReady_ = false;   // persistent images still in SHADER_READ_ONLY
};
