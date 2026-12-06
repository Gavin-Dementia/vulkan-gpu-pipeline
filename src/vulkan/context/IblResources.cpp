#include "vulkan/context/IblResources.h"
#include "vulkan/renderpass/VulkanRenderPass.h"
#include "vulkan/renderpass/VulkanFramebuffer.h"
#include "vulkan/pipeline/VulkanEnvCapturePipeline.h"
#include "vulkan/pipeline/VulkanIrradiancePipeline.h"
#include "vulkan/pipeline/VulkanPrefilterPipeline.h"
#include "vulkan/pipeline/VulkanBRDFLutPipeline.h"
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <iostream>
#include <vector>

// Moved verbatim from VulkanContext::initEnvironment() (split step 3, see
// docs/TECHNICAL_NOTES.md section 51); only device_/commandPool_/
// settings_.lightDirection() became the parameters below.
void IblResources::bake(VulkanDevice& device, VkCommandPool pool, const glm::vec3& lightDirection)
{
    constexpr uint32_t kEnvFaceSize = 512;
    constexpr uint32_t kIrradianceFaceSize = 32;   // diffuse irradiance is
        // extremely low-frequency after cosine-weighted convolution - 32
        // per face is the standard, well-tested value, not a compromise.
    constexpr VkFormat kEnvFormat = VK_FORMAT_R16G16B16A16_SFLOAT;

    environmentCubemap_.create(
        device.getPhysical(), device.get(), kEnvFaceSize, kEnvFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
    );

    // Created early (host-side only - the actual image content isn't
    // ready until the bake below completes) so the irradiance-convolution
    // draws further down, in the same command buffer, can bind it as
    // their input. Also the same instance the live skybox draw uses -
    // see CubeSamplerDescriptor's class comment.
    skyboxDescriptor_.create(
        device.get(), environmentCubemap_.cubeView(), environmentCubemap_.sampler()
    );

    // Locally-scoped bake resources - created, used, destroyed within
    // this function; only environmentCubemap_/irradianceCubemap_/
    // prefilteredCubemap_/brdfLut_ (and the persistent
    // skyboxDescriptor_/iblDescriptor_/skyboxPipeline_ created at the
    // end) survive it. One render pass, reused for three bakes - a
    // VkRenderPass encodes attachment format/structure only, not extent,
    // so the same color-only/no-depth shape backs the 512^2 environment
    // bake, the 32^2 irradiance bake, and the 128^2..8^2 prefilter mip
    // chain below (via several different framebuffers; the BRDF LUT
    // bake needs its own render pass, different format).
    VulkanRenderPass captureRenderPass;
    captureRenderPass.createColorOnly(device.get(), kEnvFormat);

    std::vector<VkImageView> faceViews;
    for (int i = 0; i < 6; i++)
        faceViews.push_back(environmentCubemap_.faceView(i));

    VkExtent2D faceExtent{ kEnvFaceSize, kEnvFaceSize };

    VulkanFramebuffer captureFramebuffer;
    captureFramebuffer.createColorOnly(device.get(), captureRenderPass.get(), faceViews, faceExtent);

    VulkanEnvCapturePipeline capturePipeline;
    capturePipeline.create(device.get(), faceExtent, captureRenderPass.get());

    // Standard cubemap capture table (LearnOpenGL's IBL tutorial / Sascha
    // Willems' Vulkan generateCubemaps() convention, not hand-derived) -
    // face order matches Vulkan's cube array-layer convention:
    // +X,-X,+Y,-Y,+Z,-Z.
    static const glm::vec3 kCaptureForward[6] = {
        { 1, 0, 0}, {-1, 0, 0}, { 0, 1, 0}, { 0,-1, 0}, { 0, 0, 1}, { 0, 0,-1}
    };
    static const glm::vec3 kCaptureUp[6] = {
        { 0,-1, 0}, { 0,-1, 0}, { 0, 0, 1}, { 0, 0,-1}, { 0,-1, 0}, { 0,-1, 0}
    };

    glm::mat4 captureProj = glm::perspective(glm::radians(90.0f), 1.0f, 0.1f, 10.0f);
    captureProj[1][1] *= -1;   // same Y-flip Camera::getProjectionMatrix() applies

    glm::vec3 sunDir = glm::normalize(-lightDirection);
    float sunCosHalfAngle = std::cos(glm::radians(2.0f));   // ~4-degree-wide sun disk

    // One-shot command buffer - exact pattern VulkanTexture::
    // transitionLayout()/copyBufferToImage() already use for setup-time
    // GPU work (src/vulkan/texture/VulkanTexture.cpp).
    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandPool = pool;
    allocInfo.commandBufferCount = 1;

    VkCommandBuffer cmd;
    vkAllocateCommandBuffers(device.get(), &allocInfo, &cmd);

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &beginInfo);

    for (int face = 0; face < 6; face++)
    {
        glm::mat4 captureView = glm::lookAt(glm::vec3(0.0f), kCaptureForward[face], kCaptureUp[face]);

        SkyCapturePushConstants pc{};
        pc.invViewProj  = glm::inverse(captureProj * captureView);
        pc.cameraPos    = glm::vec4(0.0f, 0.0f, 0.0f, 0.0f);
        pc.sunDirAndCos = glm::vec4(sunDir, sunCosHalfAngle);

        VkClearValue clearValue{};
        clearValue.color = { 0.0f, 0.0f, 0.0f, 1.0f };

        VkRenderPassBeginInfo rp{};
        rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rp.renderPass = captureRenderPass.get();
        rp.framebuffer = captureFramebuffer.get()[face];
        rp.renderArea.offset = {0, 0};
        rp.renderArea.extent = faceExtent;
        rp.clearValueCount = 1;
        rp.pClearValues = &clearValue;

        vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, capturePipeline.get());
        vkCmdPushConstants(
            cmd, capturePipeline.layout(), VK_SHADER_STAGE_FRAGMENT_BIT,
            0, sizeof(SkyCapturePushConstants), &pc
        );
        vkCmdDraw(cmd, 3, 1, 0, 0);

        vkCmdEndRenderPass(cmd);
    }

    // Orders the memory access after the 6 render passes' finalLayout
    // transitions - each face's transition is already per-subresource-
    // correct (Vulkan tracks layout per mip/layer, not per view), this
    // barrier just makes the write->read visibility explicit, matching
    // FrameRenderer.cpp's shadowBarrier/sceneBarrier precedent
    // (oldLayout==newLayout, ordering only) - AND is load-bearing here:
    // the irradiance-convolution draws right below, in this same command
    // buffer, sample environmentCubemap_, so this barrier is what makes
    // that safe (a mid-command-buffer pipeline barrier orders everything
    // before it against everything after it in submission order - no
    // second submit/wait needed).
    VkImageMemoryBarrier barrier{};
    barrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout           = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.newLayout           = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image               = environmentCubemap_.image();
    barrier.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel   = 0;
    barrier.subresourceRange.levelCount     = 1;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount     = 6;
    barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

    vkCmdPipelineBarrier(
        cmd,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        0, 0, nullptr, 0, nullptr, 1, &barrier
    );

    // --- IBL Milestone 2: diffuse irradiance convolution, same command
    // buffer, right after the environment bake it reads from. ---
    irradianceCubemap_.create(
        device.getPhysical(), device.get(), kIrradianceFaceSize, kEnvFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
    );

    std::vector<VkImageView> irrFaceViews;
    for (int i = 0; i < 6; i++)
        irrFaceViews.push_back(irradianceCubemap_.faceView(i));

    VkExtent2D irrExtent{ kIrradianceFaceSize, kIrradianceFaceSize };

    VulkanFramebuffer irradianceFramebuffer;
    irradianceFramebuffer.createColorOnly(device.get(), captureRenderPass.get(), irrFaceViews, irrExtent);

    // Reuses skyboxDescriptor_'s layout (both are just "one cube sampler
    // at binding 0") and the same kCaptureForward/kCaptureUp/captureProj
    // capture-direction table the environment bake already established -
    // baking a cubemap face is baking a cubemap face, regardless of what
    // the fragment shader does with the sampled direction.
    VulkanIrradiancePipeline irradiancePipeline;
    irradiancePipeline.create(device.get(), irrExtent, captureRenderPass.get(), skyboxDescriptor_.layout());

    for (int face = 0; face < 6; face++)
    {
        glm::mat4 captureView = glm::lookAt(glm::vec3(0.0f), kCaptureForward[face], kCaptureUp[face]);

        SkyboxPushConstants pc{};
        pc.invViewProj = glm::inverse(captureProj * captureView);
        pc.cameraPos   = glm::vec4(0.0f);

        VkClearValue clearValue{};
        clearValue.color = { 0.0f, 0.0f, 0.0f, 1.0f };

        VkRenderPassBeginInfo rp{};
        rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rp.renderPass = captureRenderPass.get();
        rp.framebuffer = irradianceFramebuffer.get()[face];
        rp.renderArea.offset = {0, 0};
        rp.renderArea.extent = irrExtent;
        rp.clearValueCount = 1;
        rp.pClearValues = &clearValue;

        vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, irradiancePipeline.get());
        VkDescriptorSet envDs = skyboxDescriptor_.set();
        vkCmdBindDescriptorSets(
            cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, irradiancePipeline.layout(),
            0, 1, &envDs, 0, nullptr
        );
        vkCmdPushConstants(
            cmd, irradiancePipeline.layout(), VK_SHADER_STAGE_FRAGMENT_BIT,
            0, sizeof(SkyboxPushConstants), &pc
        );
        vkCmdDraw(cmd, 3, 1, 0, 0);

        vkCmdEndRenderPass(cmd);
    }

    VkImageMemoryBarrier irrBarrier = barrier;
    irrBarrier.image = irradianceCubemap_.image();
    vkCmdPipelineBarrier(
        cmd,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        0, 0, nullptr, 0, nullptr, 1, &irrBarrier
    );

    // --- IBL Milestone 3: specular prefilter, same command buffer,
    // right after the irradiance bake it doesn't depend on but shares
    // captureRenderPass/skyboxDescriptor_/the capture-direction table
    // with. 5 mips (roughness 0.0/0.25/0.5/0.75/1.0), one
    // VulkanPrefilterPipeline per mip since every pipeline class in this
    // codebase bakes a static viewport at creation time (no dynamic-
    // viewport-state precedent exists to reuse instead). ---
    constexpr uint32_t kPrefilterMipLevels    = 5;
    constexpr uint32_t kPrefilterBaseFaceSize = 128;

    prefilteredCubemap_.create(
        device.getPhysical(), device.get(), kPrefilterBaseFaceSize, kEnvFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        kPrefilterMipLevels
    );

    std::vector<VulkanFramebuffer> prefilterFramebuffers(kPrefilterMipLevels);
    std::vector<VulkanPrefilterPipeline> prefilterPipelines(kPrefilterMipLevels);

    for (uint32_t mip = 0; mip < kPrefilterMipLevels; mip++)
    {
        uint32_t mipFaceSize = kPrefilterBaseFaceSize >> mip;
        VkExtent2D mipExtent{ mipFaceSize, mipFaceSize };

        std::vector<VkImageView> mipFaceViews;
        for (int face = 0; face < 6; face++)
            mipFaceViews.push_back(prefilteredCubemap_.faceView(face, mip));

        prefilterFramebuffers[mip].createColorOnly(device.get(), captureRenderPass.get(), mipFaceViews, mipExtent);
        prefilterPipelines[mip].create(device.get(), mipExtent, captureRenderPass.get(), skyboxDescriptor_.layout());

        float roughness = float(mip) / float(kPrefilterMipLevels - 1);

        for (int face = 0; face < 6; face++)
        {
            glm::mat4 captureView = glm::lookAt(glm::vec3(0.0f), kCaptureForward[face], kCaptureUp[face]);

            PrefilterPushConstants pc{};
            pc.invViewProj = glm::inverse(captureProj * captureView);
            pc.cameraPos   = glm::vec4(0.0f);
            pc.roughness   = roughness;

            VkClearValue clearValue{};
            clearValue.color = { 0.0f, 0.0f, 0.0f, 1.0f };

            VkRenderPassBeginInfo rp{};
            rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            rp.renderPass = captureRenderPass.get();
            rp.framebuffer = prefilterFramebuffers[mip].get()[face];
            rp.renderArea.offset = {0, 0};
            rp.renderArea.extent = mipExtent;
            rp.clearValueCount = 1;
            rp.pClearValues = &clearValue;

            vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);

            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, prefilterPipelines[mip].get());
            VkDescriptorSet prefilterEnvDs = skyboxDescriptor_.set();
            vkCmdBindDescriptorSets(
                cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, prefilterPipelines[mip].layout(),
                0, 1, &prefilterEnvDs, 0, nullptr
            );
            vkCmdPushConstants(
                cmd, prefilterPipelines[mip].layout(), VK_SHADER_STAGE_FRAGMENT_BIT,
                0, sizeof(PrefilterPushConstants), &pc
            );
            vkCmdDraw(cmd, 3, 1, 0, 0);

            vkCmdEndRenderPass(cmd);
        }
    }

    VkImageMemoryBarrier prefilterBarrier = barrier;
    prefilterBarrier.image                       = prefilteredCubemap_.image();
    prefilterBarrier.subresourceRange.levelCount  = kPrefilterMipLevels;
    vkCmdPipelineBarrier(
        cmd,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        0, 0, nullptr, 0, nullptr, 1, &prefilterBarrier
    );

    // --- IBL Milestone 3: BRDF integration LUT, same command buffer.
    // Zero dependency on anything else baked here (a pure function of
    // UV, no texture input) - ordered last purely for readability.
    // Different format than the HDR cubemaps, so it needs its own
    // VulkanRenderPass (can't reuse captureRenderPass). ---
    constexpr uint32_t kBrdfLutSize = 512;
    constexpr VkFormat kBrdfLutFormat = VK_FORMAT_R16G16_SFLOAT;

    brdfLut_.create(
        device.getPhysical(), device.get(), kBrdfLutSize, kBrdfLutFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
    );

    VulkanRenderPass brdfRenderPass;
    brdfRenderPass.createColorOnly(device.get(), kBrdfLutFormat);

    VkExtent2D brdfExtent{ kBrdfLutSize, kBrdfLutSize };
    VulkanFramebuffer brdfFramebuffer;
    brdfFramebuffer.createColorOnly(device.get(), brdfRenderPass.get(), { brdfLut_.view() }, brdfExtent);

    VulkanBRDFLutPipeline brdfPipeline;
    brdfPipeline.create(device.get(), brdfExtent, brdfRenderPass.get());

    VkClearValue brdfClear{};
    brdfClear.color = { 0.0f, 0.0f, 0.0f, 1.0f };

    VkRenderPassBeginInfo brdfRp{};
    brdfRp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    brdfRp.renderPass = brdfRenderPass.get();
    brdfRp.framebuffer = brdfFramebuffer.get()[0];
    brdfRp.renderArea.offset = {0, 0};
    brdfRp.renderArea.extent = brdfExtent;
    brdfRp.clearValueCount = 1;
    brdfRp.pClearValues = &brdfClear;

    vkCmdBeginRenderPass(cmd, &brdfRp, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, brdfPipeline.get());
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);

    VkImageMemoryBarrier brdfBarrier{};
    brdfBarrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    brdfBarrier.oldLayout           = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    brdfBarrier.newLayout           = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    brdfBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    brdfBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    brdfBarrier.image               = brdfLut_.image();
    brdfBarrier.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
    brdfBarrier.subresourceRange.baseMipLevel   = 0;
    brdfBarrier.subresourceRange.levelCount     = 1;
    brdfBarrier.subresourceRange.baseArrayLayer = 0;
    brdfBarrier.subresourceRange.layerCount     = 1;
    brdfBarrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    brdfBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(
        cmd,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        0, 0, nullptr, 0, nullptr, 1, &brdfBarrier
    );

    vkEndCommandBuffer(cmd);

    VkSubmitInfo submitInfo{};
    submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers    = &cmd;

    vkQueueSubmit(device.getGraphicsQueue(), 1, &submitInfo, VK_NULL_HANDLE);
    vkQueueWaitIdle(device.getGraphicsQueue());

    vkFreeCommandBuffers(device.get(), pool, 1, &cmd);

    irradiancePipeline.destroy(device.get());
    irradianceFramebuffer.destroy(device.get());
    for (uint32_t mip = 0; mip < kPrefilterMipLevels; mip++)
    {
        prefilterPipelines[mip].destroy(device.get());
        prefilterFramebuffers[mip].destroy(device.get());
    }
    brdfPipeline.destroy(device.get());
    brdfFramebuffer.destroy(device.get());
    brdfRenderPass.destroy(device.get());
    capturePipeline.destroy(device.get());
    captureFramebuffer.destroy(device.get());
    captureRenderPass.destroy(device.get());
}

void IblResources::createDescriptor(VkDevice device,
                                    VkImageView rtView, VkSampler rtSampler,
                                    VkImageView giView, VkSampler giSampler)
{
    iblDescriptor_.create(
        device,
        irradianceCubemap_.cubeView(), irradianceCubemap_.sampler(),
        prefilteredCubemap_.cubeView(), prefilteredCubemap_.sampler(),
        brdfLut_.view(), brdfLut_.sampler(),
        rtView, rtSampler,
        giView, giSampler
    );
}

// Same order VulkanContext::cleanup() used before the split (the skybox
// pipeline, which stays in VulkanContext, is destroyed just before this).
void IblResources::destroy(VkDevice device)
{
    iblDescriptor_.destroy(device);
    brdfLut_.destroy(device);
    prefilteredCubemap_.destroy(device);
    irradianceCubemap_.destroy(device);
    skyboxDescriptor_.destroy(device);
    environmentCubemap_.destroy(device);
}
