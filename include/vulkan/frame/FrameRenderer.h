#pragma once

#include <vector>
#include <vulkan/vulkan.h>

#include "vulkan/frame/FrameContext.h"
#include "vulkan/frame/FrameStats.h"
#include "vulkan/VulkanContext.h"
#include "vulkan/frame/FrameGraph.h"
#include "ui/DebugPanels.h"
#include "ui/ImGuiLayer.h"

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

    // ImGui debug windows, their texture IDs and the Viewport's queued
    // resize request (split step 5 - see ui/DebugPanels.h). Drawn by
    // ImGuiPass, polled for a resize at the top of drawFrame().
    DebugPanels panels_;

    // ImGui backend (GLFW + Vulkan, its own descriptor pool). Created
    // first in init() and destroyed last in cleanup(), the same points in
    // the Vulkan object order as when VulkanContext owned it (the end of
    // VulkanContext::init() / the start of VulkanContext::cleanup()).
    ImGuiLayer imgui_;

    // Live-resized window/swapchain (see docs/TECHNICAL_NOTES.md §39) -
    // set when vkAcquireNextImageKHR/vkQueuePresentKHR report the
    // swapchain is suboptimal/out of date, checked (alongside a direct
    // framebuffer-size comparison) at the top of the next drawFrame().
    bool swapchainNeedsRecreate_ = false;

    // Per-frame readback stats (LOD/cluster counts, GPU timing) -
    // written by readbackFrameStats(), read by DebugPanels::draw().
    FrameStats stats_;

private:
    // Phase 27 - the "Lighting" window's denoise controls, as GiDenoiser takes them.
    GiDenoiseSettings denoiseSettings() const;
    // Phase 27 - fills this frame slot's RtMotionData with last frame's
    // camera/instance transforms and asks the denoiser for a history reset
    // when anything in the reset list changed (see the .cpp).
    void updateGiDenoiseInputs();

    // Phase 27 - previous frame's transforms (valid while RT GI ran last frame).
    std::array<glm::mat4, kRtMotionInstances> giPrevTransforms_{};
    glm::mat4 giPrevViewProj_{ 1.0f };
    glm::vec3 giPrevCamPos_{ 0.0f };
    bool      giPrevValid_ = false;
    std::array<float, 16> giResetKey_{};

    void createSyncObjects();
    void createCommandBuffers();
    void createQueryPools();

    // Live-resized window/swapchain (see docs/TECHNICAL_NOTES.md §39) -
    // recreates the swapchain-derived resources FrameRenderer itself owns
    // per swapchain image (imagesInFlight/imageRenderFinished) after
    // VulkanContext::resizeSwapchain() runs, and tells ImGui's Vulkan
    // backend about a changed image count.
    void recreateSwapchainResources();

    // drawFrame() split (docs/planning/roadmap.md's "Refactor backlog" #1) - each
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
    // VulkanContext::rtShadowsActive() || rtGiActive()).
    void recordRayTracingPass(VkCommandBuffer cmd);

    void recordShadowPass(VkCommandBuffer cmd);
    void recordRefractionCopy(VkCommandBuffer cmd);
    void recordScenePass(VkCommandBuffer cmd);
    void recordUIPass(VkCommandBuffer cmd, uint32_t imageIndex);
};

