#include "ui/DebugPanels.h"
#include "vulkan/VulkanContext.h"
#include "vulkan/frame/FrameStats.h"
#include "imgui.h"
#include "imgui_internal.h"   // DockBuilder* - one-time default dock layout, see draw()
#include "imgui_impl_vulkan.h"

#include <algorithm>
#include <cstdint>

void DebugPanels::init(VulkanContext& ctx)
{
    context = &ctx;

    // Debug-only: register the shadow map with ImGui so the "Shadow Map"
    // window (draw(), below) can preview it - Milestone 1's
    // verification step, before any shading code samples it.
    shadowMapDebugSet_ = ImGui_ImplVulkan_AddTexture(
        context->shadow().map().view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    // Registers the offscreen scene color target so the "Viewport" window
    // (draw(), below) can display the live 3D scene - same mechanism as
    // the shadow map preview just above, aimed at the color target instead.
    sceneViewportSet_ = ImGui_ImplVulkan_AddTexture(
        context->sceneColorTarget().view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    // Phase 24 - "RT Debug" window preview of the RT output image. Only
    // exists when RT is available; the window shows a text notice otherwise.
    if (context->rt().ready())
    {
        rtDebugSet_ = ImGui_ImplVulkan_AddTexture(
            context->rt().image().sampler(), context->rt().image().view(),
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        rtGiDebugSet_ = ImGui_ImplVulkan_AddTexture(
            context->rt().giImage().sampler(), context->rt().giImage().view(),
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        rtGiDenoiseDebugSet_ = ImGui_ImplVulkan_AddTexture(
            context->rt().denoiser().debugImage().sampler(), context->rt().denoiser().debugImage().view(),
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
}

// Moved verbatim from FrameRenderer::init()'s ImGuiPass lambda (VulkanContext
// split step 5, docs/TECHNICAL_NOTES.md section 51) - everything between
// ImGuiLayer::beginFrame() and ImGuiLayer::render().
void DebugPanels::draw(const FrameStats& stats)
{
    ImGuiID dockspaceId = ImGui::GetID("MainDockSpace");
    ImGui::DockSpaceOverViewport(dockspaceId, ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode);

    if (!dockLayoutInitialized_)
    {
        dockLayoutInitialized_ = true;

        ImGui::DockBuilderRemoveNode(dockspaceId);
        ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dockspaceId, ImGui::GetMainViewport()->Size);

        ImGuiID dockMain = dockspaceId;
        ImGuiID dockRight = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Right, 0.28f, nullptr, &dockMain);

        ImGui::DockBuilderDockWindow("Viewport", dockMain);
        ImGui::DockBuilderDockWindow("GPU Culling Stats", dockRight);
        ImGui::DockBuilderDockWindow("Lighting", dockRight);
        ImGui::DockBuilderDockWindow("Shadow Map", dockRight);
        ImGui::DockBuilderDockWindow("RT Debug", dockRight);

        ImGui::DockBuilderFinish(dockspaceId);
    }

    // The live 3D scene, rendered offscreen by GeometryPass above -
    // this is the "extra area" change: debug windows dock beside
    // this instead of floating on top of the rendered grid.
    ImGui::Begin("Viewport");

    // Live-resized viewport target (see docs/TECHNICAL_NOTES.md
    // §36): detect the docked panel's current pixel size and, if
    // it differs from the offscreen target's, queue a resize -
    // applied at the top of the *next* frame (see drawFrame()),
    // not here, since this frame's GeometryPass has already
    // recorded draws against the current sceneFramebuffer_/
    // pipeline_ by the time ImGuiPass runs. No debounce: while
    // the panel border is actively being dragged, this can queue
    // (and drawFrame() apply) a resize on consecutive frames -
    // a real, accepted stall/hitch during an active drag, traded
    // for keeping this path simple (see resizeSceneTarget()'s
    // own comment).
    ImVec2 viewportAvail = ImGui::GetContentRegionAvail();
    VkExtent2D sceneExtent = context->sceneColorTarget().extent();
    uint32_t availWidth  = static_cast<uint32_t>(std::max(viewportAvail.x, 1.0f));
    uint32_t availHeight = static_cast<uint32_t>(std::max(viewportAvail.y, 1.0f));
    if (availWidth != sceneExtent.width || availHeight != sceneExtent.height)
    {
        resizePending_ = true;
        pendingWidth_  = availWidth;
        pendingHeight_ = availHeight;
    }

    ImGui::Image((ImTextureID)(intptr_t)sceneViewportSet_, viewportAvail);
    ImGui::End();

    ImGui::Begin("GPU Culling Stats");
    // ImGui::Text("Visible: %u / %u", context->getLastVisibleCount(), VulkanContext::OBJECT_COUNT);
    ImGui::Text("LOD0 (near):   %u", stats.visibleCount[0]);
    ImGui::Text("LOD1 (mid):    %u", stats.visibleCount[1]);
    ImGui::Text("LOD2 (far):    %u", stats.visibleCount[2]);
    ImGui::Text("Total visible: %u / %u",
        stats.visibleCount[0] +
        stats.visibleCount[1] +
        stats.visibleCount[2],
        VulkanContext::OBJECT_COUNT);
    ImGui::Text("Camera: (%.1f, %.1f, %.1f)",
        context->camera().position().x,
        context->camera().position().y,
        context->camera().position().z
    );

    // Hierarchical (coarse + fine) culling: how many of the 64
    // clusters the coarse pass rejected before the fine per-object
    // pass ran - drag the camera until a whole edge cluster leaves
    // the frustum and this count should drop by 1.
    ImGui::Separator();
    ImGui::Text("Clusters visible (camera): %u / %u",
        stats.clusterVisibleCamera, VulkanContext::CLUSTER_COUNT);
    ImGui::Text("Clusters visible (light):   %u / %u",
        stats.clusterVisibleLight, VulkanContext::CLUSTER_COUNT);

    // LOD thresholds - screen-space projected size (px), not a
    // flat world-space distance (see docs/TECHNICAL_NOTES.md for
    // why: a flat distance pair means the same threshold implies
    // a different apparent size at a different FOV/resolution,
    // where a screen-size threshold stays meaningful). Setters
    // keep LOD1 >= LOD2 so the shader's if/else-if chain stays
    // sane (screen size shrinks with distance, the inverse of the
    // old distance-based invariant).
    ImGui::Separator();
    ImGui::Text("LOD Thresholds (screen size, px)");
    float lod1Size = context->settings().lod1ScreenSize();
    if (ImGui::SliderFloat("LOD1 Screen Size", &lod1Size, 1.0f, 400.0f, "%.1f px"))
        context->settings().setLod1ScreenSize(lod1Size);

    float lod2Size = context->settings().lod2ScreenSize();
    if (ImGui::SliderFloat("LOD2 Screen Size", &lod2Size, 1.0f, 400.0f, "%.1f px"))
        context->settings().setLod2ScreenSize(lod2Size);

    // Mesh-detail-derived LOD2 default (see docs/TECHNICAL_NOTES.md
    // §40) - shows the actual triangle counts behind lod2DetailRatio()
    // so the ratio driving the default above isn't just an opaque
    // number, plus a way back to it after dragging the slider.
    ImGui::Text("Mesh detail: LOD0 %u tris, LOD1 %u tris, LOD2 %u tris",
        context->lod0TriangleCount(),
        context->lod1TriangleCount(),
        context->lod2TriangleCount());
    ImGui::Text("LOD2/LOD1 detail ratio: %.1f%%", context->lod2DetailRatio() * 100.0f);
    if (ImGui::Button("Reset LOD2 to mesh-derived default"))
        context->resetLod2ScreenSizeToMeshDefault();

    // Mutual-collision bounciness (TECHNICAL_NOTES.md §30) -
    // runtime-tunable for the same "find the feel by eye" reason
    // as the LOD thresholds above. 0 = instances stop dead on
    // contact, 1 = fully elastic bounce.
    ImGui::Separator();
    ImGui::Text("Collision");
    float restitution = context->scene().restitution();
    if (ImGui::SliderFloat("Restitution", &restitution, 0.0f, 1.0f, "%.2f"))
        context->scene().setRestitution(restitution);

    // Interactive deltaTime clamp (see docs/TECHNICAL_NOTES.md
    // section 37) - off by default, preserving this project's
    // original uncapped-deltaTime behavior. Doubles as a live
    // demonstration of section 37's diagnosis: drag Restitution to
    // 1.0, resize the Viewport panel to trigger a vkDeviceWaitIdle
    // stall, then toggle this on/off to see the difference a
    // clamped vs. unclamped deltaTime spike makes to the
    // resulting collision response.
    ImGui::Separator();
    ImGui::Text("Simulation Timing");
    bool clampDt = context->scene().clampDeltaTimeEnabled();
    if (ImGui::Checkbox("Clamp Delta Time", &clampDt))
        context->scene().setClampDeltaTimeEnabled(clampDt);
    if (clampDt)
    {
        float maxDt = context->scene().maxDeltaTime();
        if (ImGui::SliderFloat("Max Delta Time (s)", &maxDt, 1.0f / 60.0f, 0.5f, "%.3f"))
            context->scene().setMaxDeltaTime(maxDt);
    }

    // Master texture toggle (§44) - off by default, reproducing
    // Phase 8 milestone 1's flat, push-constant-only PBR shading
    // (no material texture detail, but still real lighting/
    // shadows/IBL). Lets the improvement Phase 8 milestone 2/
    // Phase 20 made be demonstrated on demand instead of only
    // ever seen as the permanent default.
    ImGui::Separator();
    ImGui::Text("Material");
    bool texturesEnabled = context->settings().texturesEnabled();
    if (ImGui::Checkbox("Enable Textures", &texturesEnabled))
        context->settings().setTexturesEnabled(texturesEnabled);

    // Alpha-blended grid/projectile material (see
    // docs/TECHNICAL_NOTES.md §43) - dragging Grid Alpha below 1.0
    // switches GeometryPass onto transparentPipeline_ and reverses
    // the LOD draw order for correct back-to-front blending.
    // "Enable Transparency Sort" only matters once alpha < 1.0 -
    // turn it off to see the blending-order bug it fixes (nearby
    // grid instances overlapping incorrectly), same demonstrate-
    // the-bug pattern as Clamp Delta Time above.
    ImGui::Separator();
    ImGui::Text("Transparency");
    float gridAlpha = context->settings().gridAlpha();
    if (ImGui::SliderFloat("Grid Alpha", &gridAlpha, 0.0f, 1.0f, "%.2f"))
        context->settings().setGridAlpha(gridAlpha);
    bool sortEnabled = context->settings().transparencySortEnabled();
    if (ImGui::Checkbox("Enable Transparency Sort", &sortEnabled))
        context->settings().setTransparencySortEnabled(sortEnabled);

    // Phase 23 M1 (docs/planning/roadmap.md) - global refraction toggle,
    // takes priority over Grid Alpha above when both are set (see
    // GeometryPass's pipeline selection). IOR ~1.33 = water,
    // ~1.5 = glass.
    bool refractionEnabled = context->settings().refractionEnabled();
    if (ImGui::Checkbox("Enable Refraction (glass/jelly)", &refractionEnabled))
        context->settings().setRefractionEnabled(refractionEnabled);
    float ior = context->settings().refractionIOR();
    if (ImGui::SliderFloat("IOR", &ior, 1.0f, 2.5f, "%.2f"))
        context->settings().setRefractionIOR(ior);

    // Phase 23 M2 (docs/planning/roadmap.md) - mixed opaque + special-
    // material grid. "Special" is whichever material the controls
    // above currently select (alpha-blend or refractive) - this
    // just decides how many instances get it, not what it is.
    bool mixedMaterials = context->settings().mixedMaterialsEnabled();
    if (ImGui::Checkbox("Enable Mixed Materials", &mixedMaterials))
        context->settings().setMixedMaterialsEnabled(mixedMaterials);
    int materialStride = static_cast<int>(context->settings().materialStride());
    if (ImGui::SliderInt("Special Material Every N", &materialStride, 1, 20))
        context->settings().setMaterialStride(static_cast<uint32_t>(materialStride));

    ImGui::Separator();
    ImGui::Text("GPU Timing (ms)");
    if (context->device().supportsTimestampQueries())
    {
        const auto& timing = stats.gpu;
        ImGui::Text("Culling (Compute): %.3f", timing.cullingMs);
        if (context->rt().ready())
            ImGui::Text("Ray Tracing:       %.3f", timing.rayTracingMs);
        else
            ImGui::Text("Ray Tracing:       N/A");
        ImGui::Text("Shadow Pass:       %.3f", timing.shadowMs);
        ImGui::Text("Graphics (Geo+UI): %.3f", timing.graphicsMs);
        ImGui::Text("Total GPU:         %.3f", timing.totalMs);
    }
    else
    {
        ImGui::Text("N/A - GPU does not support timestamp queries");
    }
    ImGui::End();

    // Interactive lighting tuning - turns "does the lighting look
    // right" into something verifiable in real time rather than a
    // one-time eyeball check.
    ImGui::Begin("Lighting");
    glm::vec3 lightDir = context->settings().lightDirection();
    if (ImGui::SliderFloat3("Direction", &lightDir.x, -1.0f, 1.0f))
        context->settings().setLightDirection(lightDir);

    glm::vec3 lightColor = context->settings().lightColor();
    if (ImGui::ColorEdit3("Color", &lightColor.x))
        context->settings().setLightColor(lightColor);

    float lightIntensity = context->settings().lightIntensity();
    if (ImGui::SliderFloat("Intensity", &lightIntensity, 0.0f, 10.0f))
        context->settings().setLightIntensity(lightIntensity);

    float shadowBias = context->settings().shadowBias();
    if (ImGui::SliderFloat("Shadow Bias", &shadowBias, 0.0001f, 0.02f, "%.4f"))
        context->settings().setShadowBias(shadowBias);
    if (context->rtShadowsActive())
        ImGui::TextDisabled("Bias only affects shadow-map fallback pixels");

    // Phase 25 - shadow technique. "Ray traced" replaces the
    // shadow-map term with one hard RT shadow ray per pixel,
    // falling back to the shadow map where RT and raster disagree
    // about the visible surface (see pbr.glsl sceneShadow()).
    {
        const bool available = context->rt().shadowsAvailable();
        int mode = (available && context->settings().rtShadowsEnabled()) ? 1 : 0;
        const char* modes[] = { "Shadow map", "Ray traced" };
        if (!available)
            ImGui::BeginDisabled();
        if (ImGui::Combo("Shadows", &mode, modes, IM_ARRAYSIZE(modes)))
            context->settings().setRtShadowsEnabled(mode == 1);
        if (context->rtShadowsActive())
        {
            bool showFallback = context->settings().rtShadowFallbackDebug();
            if (ImGui::Checkbox("Show shadow-map fallback (magenta)", &showFallback))
                context->settings().setRtShadowFallbackDebug(showFallback);
        }
        if (!available)
        {
            ImGui::EndDisabled();
            if (context->device().rayTracingForceDisabled())
                ImGui::TextWrapped("Ray tracing disabled (RENDERER_DISABLE_RT=1)");
            else if (!context->rt().ready())
                ImGui::TextWrapped("Ray tracing not supported on %s", context->device().deviceName());
            else
                ImGui::TextWrapped("RT shadows unavailable (push constant limit)");
        }
    }

    // Phase 26 - indirect diffuse technique. "Ray traced" replaces
    // the irradiance-cubemap term with one-bounce RT GI where RT
    // and raster agree about the visible surface (pbr.glsl
    // sceneIrradiance()). Specular IBL is unchanged.
    {
        const bool available = context->rt().giAvailable();
        int mode = (available && context->settings().rtGiEnabled()) ? 1 : 0;
        const char* modes[] = { "IBL irradiance", "Ray traced (1 bounce)" };
        if (!available)
            ImGui::BeginDisabled();
        if (ImGui::Combo("Indirect diffuse", &mode, modes, IM_ARRAYSIZE(modes)))
            context->settings().setRtGiEnabled(mode == 1);
        if (context->rtGiActive())
        {
            int rays = context->settings().rtGiRaysPerPixel();
            if (ImGui::SliderInt("GI rays/pixel", &rays, 1, 16))
                context->settings().setRtGiRaysPerPixel(rays);
            bool showFallback = context->settings().rtGiFallbackDebug();
            if (ImGui::Checkbox("Show GI fallback (cyan)", &showFallback))
                context->settings().setRtGiFallbackDebug(showFallback);

            // Phase 27 - denoiser (GiDenoiser). Views 3/4 only change the
            // "RT GI" image in the RT Debug window, not the viewport.
            bool denoise = context->settings().rtGiDenoise();
            if (ImGui::Checkbox("Denoise", &denoise))
                context->settings().setRtGiDenoise(denoise);
            if (denoise)
            {
                int view = context->settings().rtGiDenoiseView();
                const char* views[] = { "Final", "Temporal only", "Raw", "History length", "Variance" };
                if (ImGui::Combo("Denoise view", &view, views, IM_ARRAYSIZE(views)))
                    context->settings().setRtGiDenoiseView(view);
                int iterations = context->settings().rtGiAtrousIterations();
                if (ImGui::SliderInt("A-trous iterations", &iterations, 1, 5))
                    context->settings().setRtGiAtrousIterations(iterations);
                if (ImGui::Button("Reset history"))
                    context->rt().denoiser().requestReset();
            }
        }
        if (!available)
        {
            ImGui::EndDisabled();
            if (context->device().rayTracingForceDisabled())
                ImGui::TextWrapped("Ray tracing disabled (RENDERER_DISABLE_RT=1)");
            else if (!context->rt().ready())
                ImGui::TextWrapped("Ray tracing not supported on %s", context->device().deviceName());
            else
                ImGui::TextWrapped("RT GI unavailable (push constant limit)");
        }
    }

    // Phase 26 - ground plane (raster + TLAS). Default off.
    {
        bool ground = context->settings().groundPlaneEnabled();
        if (ImGui::Checkbox("Ground plane", &ground))
            context->settings().setGroundPlaneEnabled(ground);
        if (ground)
        {
            glm::vec3 albedo = context->settings().groundAlbedo();
            if (ImGui::ColorEdit3("Ground albedo", &albedo.x))
                context->settings().setGroundAlbedo(albedo);
        }
    }
    ImGui::End();

    // Milestone 1 verification: the grid's silhouette (from the
    // light's point of view) should be visible here and rotate
    // with the Direction slider above, before any shading code
    // depends on the shadow map (see docs/TECHNICAL_NOTES.md).
    ImGui::Begin("Shadow Map");
    ImGui::Image((ImTextureID)(intptr_t)shadowMapDebugSet_, ImVec2(256.0f, 256.0f));
    ImGui::End();

    // Phase 24 - RT Debug view: one flat color per TLAS instance
    // (white = projectile). Verifies the TLAS lines up with the
    // raster Viewport - including after a blast and while spinning -
    // before any RT lighting depends on it.
    ImGui::Begin("RT Debug");
    if (context->rt().ready())
    {
        bool rtDebug = context->settings().rtDebugEnabled();
        if (ImGui::Checkbox("Enable RT Debug View", &rtDebug))
            context->settings().setRtDebugEnabled(rtDebug);

        if (rtDebug)
        {
            ImGui::Text("TLAS instances: %u", context->rt().tlas().lastInstanceCount());
            // Phase 25 - with RT shadows on, the shadow pipeline
            // owns the RT image (it's what raster reads), so this
            // view shows that buffer instead of instance colors.
            if (context->rtShadowsActive())
                ImGui::TextWrapped("Showing RT shadow buffer (R = lit, G = distance)");

            // Fit to the panel width at the Viewport's aspect ratio.
            VkExtent2D ext = context->rt().image().extent();
            float w = ImGui::GetContentRegionAvail().x;
            float h = w * static_cast<float>(ext.height) / static_cast<float>(ext.width);
            ImGui::Image((ImTextureID)(intptr_t)rtDebugSet_, ImVec2(w, h));

            // Phase 26 - the GI buffer, raw HDR rgb (no tonemap).
            // Phase 27 - after the denoiser; History length / Variance
            // views show the denoiser's debug image instead.
            if (context->rtGiActive())
            {
                const int view = context->settings().rtGiDenoiseView();
                const bool debugView = context->settings().rtGiDenoise() && view >= 3;
                ImGui::TextWrapped(debugView ? (view == 3 ? "GI history length (heatmap, 32 = red)"
                                                          : "GI variance (heatmap)")
                                             : "GI buffer (HDR rgb, as the viewport uses it)");
                ImGui::Image((ImTextureID)(intptr_t)(debugView ? rtGiDenoiseDebugSet_ : rtGiDebugSet_),
                             ImVec2(w, h));
            }
        }
    }
    else if (context->device().rayTracingForceDisabled())
    {
        ImGui::TextWrapped("Ray tracing disabled (RENDERER_DISABLE_RT=1)");
    }
    else
    {
        ImGui::TextWrapped("Ray tracing not supported on %s", context->device().deviceName());
    }
    ImGui::End();
}

bool DebugPanels::takeResizeRequest(uint32_t& width, uint32_t& height) const
{
    width  = pendingWidth_;
    height = pendingHeight_;
    return resizePending_;
}

// Called by FrameRenderer::drawFrame() right after
// VulkanContext::resizeSceneTarget(): the Viewport texture ID was bound to
// the old, now-destroyed VkImageView, and ImGui has no way to know that
// image view changed out from under it otherwise.
void DebugPanels::onSceneTargetResized()
{
    ImGui_ImplVulkan_RemoveTexture(sceneViewportSet_);
    sceneViewportSet_ = ImGui_ImplVulkan_AddTexture(
        context->sceneColorTarget().view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    // Phase 24 - same reason: resizeSceneTarget() recreated the RT
    // output image, so the old view this texture ID points at is gone.
    if (rtDebugSet_ != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(rtDebugSet_);
        rtDebugSet_ = ImGui_ImplVulkan_AddTexture(
            context->rt().image().sampler(), context->rt().image().view(),
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    // Phase 26 - and the GI image.
    if (rtGiDebugSet_ != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(rtGiDebugSet_);
        rtGiDebugSet_ = ImGui_ImplVulkan_AddTexture(
            context->rt().giImage().sampler(), context->rt().giImage().view(),
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    // Phase 27 - and the denoiser's debug image.
    if (rtGiDenoiseDebugSet_ != VK_NULL_HANDLE)
    {
        ImGui_ImplVulkan_RemoveTexture(rtGiDenoiseDebugSet_);
        rtGiDenoiseDebugSet_ = ImGui_ImplVulkan_AddTexture(
            context->rt().denoiser().debugImage().sampler(), context->rt().denoiser().debugImage().view(),
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    resizePending_ = false;
}
