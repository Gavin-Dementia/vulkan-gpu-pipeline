#pragma once

#include <cstdint>
#include <vulkan/vulkan.h>

class VulkanContext;
struct FrameStats;

// The ImGui debug UI (VulkanContext split step 5 - see
// docs/TECHNICAL_NOTES.md section 51): default dock layout and the
// Viewport / GPU Culling Stats / Lighting / Shadow Map / RT Debug windows,
// plus the ImGui texture IDs they display. Moved out of FrameRenderer's
// ImGuiPass lambda, behavior unchanged. ImGuiLayer stays the backend
// (init, beginFrame, render); this is only the content between
// beginFrame() and render(). Owned by FrameRenderer (panels_). Reads and
// writes VulkanContext's settings()/scene() through the widgets; owns no
// Vulkan objects besides the ImGui texture descriptor sets, which the
// ImGui backend's pool frees on shutdown.
class DebugPanels
{
public:
    // Registers the Shadow Map, Viewport and (with RT) RT/GI textures with
    // ImGui. Called once from FrameRenderer::init(), after the FrameGraph
    // is built.
    void init(VulkanContext& ctx);

    // Every window, once per frame, between ImGuiLayer::beginFrame() and
    // ImGuiLayer::render(). stats: FrameRenderer's per-frame readback.
    void draw(const FrameStats& stats);

    // Live-resized viewport target (docs/TECHNICAL_NOTES.md section 36):
    // draw() queues a resize when the Viewport window's size differs from
    // the scene target's. FrameRenderer::drawFrame() polls this at the top
    // of the next frame; true = resize to width x height, then call
    // onSceneTargetResized(), which re-registers the textures and clears
    // the request.
    bool takeResizeRequest(uint32_t& width, uint32_t& height) const;
    void onSceneTargetResized();

private:
    VulkanContext* context = nullptr;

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
    // Phase 27 - the denoiser's History length / Variance image.
    VkDescriptorSet rtGiDenoiseDebugSet_ = VK_NULL_HANDLE;

    // One-time default dock layout (Viewport centered, debug windows
    // docked to the right) - applied only on the first UI-stage frame so
    // a manually-rearranged layout isn't stomped on every frame after.
    bool dockLayoutInitialized_ = false;

    bool     resizePending_ = false;
    uint32_t pendingWidth_  = 0;
    uint32_t pendingHeight_ = 0;
};
