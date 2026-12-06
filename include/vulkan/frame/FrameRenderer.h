#pragma once

#include <vector>
#include <vulkan/vulkan.h>

#include "vulkan/frame/FrameContext.h"
#include "vulkan/frame/FrameStats.h"
#include "vulkan/VulkanContext.h"
#include "vulkan/frame/FrameGraph.h"

class FrameRenderer
{
public:
    void init(VulkanContext& context);

    void drawFrame();

    void cleanup();

    uint32_t getImageCount() const
    {  return context->swapchain().getImageViews().size();  }

private:
    VulkanContext* context = nullptr;
    FrameGraph* graph = nullptr;

    std::vector<FrameContext> frames;
    std::vector<VkSemaphore> imageRenderFinished;
    std::vector<VkFence> imagesInFlight;

    uint32_t currentFrame = 0;

    // Monotonic frame count (unlike currentFrame, which wraps) - used to
    // know whether a given frame slot's query pool has ever actually been
    // written to before its first readback attempt (see drawFrame()).
    uint64_t frameCounter_ = 0;

    // Debug-only: shadow map registered with ImGui so its "Shadow Map"
    // window can preview the light-space depth image (Milestone 1 -
    // verifies the shadow pass before any shading code depends on it).
    VkDescriptorSet shadowMapDebugSet_ = VK_NULL_HANDLE;

    // Scene color target registered with ImGui so the dockable "Viewport"
    // window can display the live 3D scene (see PassStage::UI).
    VkDescriptorSet sceneViewportSet_ = VK_NULL_HANDLE;

    // Phase 24 - RT output image registered with ImGui for the "RT Debug"
    // window. VK_NULL_HANDLE when RT isn't available. Re-registered after
    // every scene-target resize, same as sceneViewportSet_.
    VkDescriptorSet rtDebugSet_ = VK_NULL_HANDLE;
    // Phase 26 - same, for the GI image (shown while RT GI is active).
    VkDescriptorSet rtGiDebugSet_ = VK_NULL_HANDLE;

    // One-time default dock layout (Viewport centered, debug windows
    // docked to the right) - applied only on the first UI-stage frame so
    // a manually-rearranged layout isn't stomped on every frame after.
    bool dockLayoutInitialized_ = false;

    bool     resizePending_ = false;
    uint32_t pendingWidth_  = 0;
    uint32_t pendingHeight_ = 0;

    // Live-resized window/swapchain (see docs/TECHNICAL_NOTES.md §39) -
    // set when vkAcquireNextImageKHR/vkQueuePresentKHR report the
    // swapchain is suboptimal/out of date, checked (alongside a direct
    // framebuffer-size comparison) at the top of the next drawFrame().
    bool swapchainNeedsRecreate_ = false;

    // Per-frame readback stats (LOD/cluster counts, GPU timing) -
    // written by readbackFrameStats(), read by the ImGui panel.
    FrameStats stats_;

private:
    void createSyncObjects();
    void createCommandBuffers();
    void createQueryPools();

    // Live-resized window/swapchain (see docs/TECHNICAL_NOTES.md §39) -
    // recreates the swapchain-derived resources FrameRenderer itself owns
    // per swapchain image (imagesInFlight/imageRenderFinished) after
    // VulkanContext::resizeSwapchain() runs, and tells ImGui's Vulkan
    // backend about a changed image count.
    void recreateSwapchainResources();

    // drawFrame() split (roadmap.md's "Refactor backlog" #1) - each
    // record*() records exactly one render pass (or, for
    // readbackFrameStats(), one CPU-side readback group) into the
    // command buffer, in the same place and with the same behavior as
    // when this was all inline in drawFrame(). Pure mechanical
    // extraction, no logic change - drawFrame() itself still owns
    // ordering, the GPU-timestamp writes between passes, and command
    // buffer begin/end/submit/present.
    void readbackFrameStats(const FrameContext& frame);
    void recordComputePass(VkCommandBuffer cmd);
    // Phase 24 - TLAS build + RayTracingPass + the RT images' layout
    // transitions. A no-op unless rt().ready() && (rtDebugEnabled() ||
    // rtShadowsActive() || rtGiActive()).
    void recordRayTracingPass(VkCommandBuffer cmd);

    // Phase 25 - RT shadows requested and available this frame. Drives
    // the RT pass's pipeline choice and SceneData.shadowParams.w.
    bool rtShadowsActive() const
    {
        return context->rt().shadowsAvailable() && context->settings().rtShadowsEnabled();
    }
    // Phase 26 - RT GI requested and available this frame. Drives the GI
    // trace in RayTracingPass and SceneData.lightDirection.w.
    bool rtGiActive() const
    {
        return context->rt().giAvailable() && context->settings().rtGiEnabled();
    }
    void recordShadowPass(VkCommandBuffer cmd);
    void recordRefractionCopy(VkCommandBuffer cmd);
    void recordScenePass(VkCommandBuffer cmd);
    void recordUIPass(VkCommandBuffer cmd, uint32_t imageIndex);
};

