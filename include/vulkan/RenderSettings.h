#pragma once

#include <glm/glm.hpp>
#include <cstdint>

// User-tunable render settings (VulkanContext split step 1 - see
// docs/TECHNICAL_NOTES.md §51). Plain values with get/set, no GPU
// resources: owned by VulkanContext (VulkanContext::settings()), read
// and written by FrameRenderer's passes and ImGui panel. Capabilities
// (rt().ready(), rt().shadowsAvailable(), rt().giAvailable() - see
// RayTracingResources) and anything that needs mesh data
// (resetLod2ScreenSizeToMeshDefault()) stay with VulkanContext. Every
// setter keeps the clamp/invariant it had there.
class RenderSettings
{
public:
    glm::vec3 lightDirection() const { return lightDirection_; }
    glm::vec3 lightColor()     const { return lightColor_; }
    float     lightIntensity() const { return lightIntensity_; }
    void setLightDirection(const glm::vec3& d) { lightDirection_ = d; }
    void setLightColor(const glm::vec3& c)     { lightColor_ = c; }
    void setLightIntensity(float i)            { lightIntensity_ = i; }

    // Base shadow bias (triangle.frag scales it by 1-dot(N,L), see
    // calcShadow()) - runtime-tunable via the "Lighting" ImGui window
    // instead of a shader constant, since the right value depends on
    // shadow map resolution/scene scale and is easiest to find by eye.
    float shadowBias() const          { return shadowBias_; }
    void  setShadowBias(float b)      { shadowBias_ = b; }

    // LOD selection thresholds, in screen-space projected pixels rather
    // than world-space distance (see docs/TECHNICAL_NOTES.md for the
    // transition) - runtime-tunable via the "GPU Culling Stats" ImGui
    // window, same "easier to find by eye than to compute, expose it"
    // reasoning as shadowBias_ above. Uploaded to the GPU every frame as
    // part of FrustumPlanes::lodParams (GPUCullingPass in
    // FrameRenderer.cpp), not a separate buffer; culling.comp derives an
    // object's approximate on-screen size from its bounding sphere,
    // camera distance, and the frame's screen-projection scale, then
    // compares against these thresholds.
    float lod1ScreenSize() const { return lod1ScreenSize_; }
    float lod2ScreenSize() const { return lod2ScreenSize_; }
    // Setters keep lod1ScreenSize_ >= lod2ScreenSize_ - the inverse of the
    // old world-distance invariant, since screen size shrinks as distance
    // grows: LOD1's threshold (the LOD0/LOD1 boundary, closer/bigger) must
    // stay the larger pixel value, LOD2's (the LOD1/LOD2 boundary,
    // farther/smaller) the smaller one. culling.comp's if/else-if chain
    // (screenSize > LOD1 -> LOD0, screenSize > LOD2 -> LOD1, else -> LOD2)
    // silently misbehaves if the thresholds cross.
    void setLod1ScreenSize(float s)
    {
        lod1ScreenSize_ = s;
        if (lod2ScreenSize_ > lod1ScreenSize_) lod2ScreenSize_ = lod1ScreenSize_;
    }
    void setLod2ScreenSize(float s) { lod2ScreenSize_ = (s > lod1ScreenSize_) ? lod1ScreenSize_ : s; }

    // Grid/projectile opacity (see docs/TECHNICAL_NOTES.md §43) - drives
    // both the material push constant's alpha (triangle.frag) and which
    // pipeline GeometryPass binds: pipeline_ (opaque) at 1.0, or
    // transparentPipeline_ (alpha-blended) for anything less. Default 1.0
    // keeps existing behavior byte-for-byte unchanged - the transparent
    // path is entirely opt-in.
    float gridAlpha() const { return gridAlpha_; }
    void  setGridAlpha(float a) { gridAlpha_ = glm::clamp(a, 0.0f, 1.0f); }
    bool  isTransparent() const { return gridAlpha_ < 1.0f; }

    // Gates sortInstances.comp's dispatch (see VulkanContext::
    // sortPipeline()) - default on, so transparency looks correct out of
    // the box; exposed as a toggle purely to demonstrate the blending-order
    // bug it fixes, same "prove the mechanism, verify by eye" pattern as
    // VulkanContext's clampDeltaTimeEnabled_.
    bool  transparencySortEnabled() const { return transparencySortEnabled_; }
    void  setTransparencySortEnabled(bool e) { transparencySortEnabled_ = e; }

    // Master texture toggle (§44) - default off, so the grid/projectile
    // render with Phase 8 milestone 1's flat, push-constant-only PBR
    // shading (real lighting/shadows/IBL, no material texture detail)
    // until explicitly enabled. Drives MaterialPushConstants::
    // metallicRoughness.z, which triangle.frag branches on.
    bool  texturesEnabled() const { return texturesEnabled_; }
    void  setTexturesEnabled(bool e) { texturesEnabled_ = e; }

    // Global refraction toggle (mirrors gridAlpha()'s whole-grid scope -
    // see roadmap's M1 "open question", resolved global-first) - default
    // off, existing behavior unchanged until explicitly enabled. Takes
    // priority over gridAlpha()/transparentPipeline_ when both would
    // otherwise apply (GeometryPass in FrameRenderer.cpp).
    bool  refractionEnabled() const { return refractionEnabled_; }
    void  setRefractionEnabled(bool e) { refractionEnabled_ = e; }
    // Index of refraction, pushed through MaterialPushConstants::
    // metallicRoughness.w (see SceneData.h). >= 1.0 always (refract()
    // below 1.0 would mean the material bends light less than air, not a
    // real dielectric); the setter enforces that floor the same way
    // SceneSimulation::setRestitution() and setLod1ScreenSize() enforce
    // their own invariants.
    float refractionIOR() const { return refractionIOR_; }
    void  setRefractionIOR(float ior) { refractionIOR_ = glm::max(ior, 1.0f); }

    // Phase 23 M2 (docs/planning/roadmap.md) - mixed opaque + special-material
    // instances in the same grid. Default off, so the whole grid stays
    // one shared material (pipeline_ vs. transparentPipeline_ vs.
    // refractivePipeline_ picked by gridAlpha()/refractionEnabled(), same
    // as before M2) until explicitly turned on. When on, every
    // materialStride()'th instance (index 0, N, 2N, ...) uses whichever
    // special pipeline gridAlpha()/refractionEnabled() currently select,
    // and every other instance stays on the always-opaque pipeline_
    // regardless of those toggles - see GeometryPass in FrameRenderer.cpp.
    bool  mixedMaterialsEnabled() const { return mixedMaterialsEnabled_; }
    void  setMixedMaterialsEnabled(bool e) { mixedMaterialsEnabled_ = e; }
    // Clamped to >= 1 - a stride of 0 would make every instance special
    // via i % 0, undefined behavior in the CPU-side flag computation.
    uint32_t materialStride() const { return materialStride_; }
    void     setMaterialStride(uint32_t n) { materialStride_ = glm::max(n, 1u); }

    // Phase 26 - static ground plane (see GroundPlane.h). Default off, so
    // default rendering is unchanged; while on it is drawn in raster and
    // (with RT) added to the TLAS. groundAlbedo() feeds both the raster
    // push constant and RtGiPush, so bounce color always matches.
    bool  groundPlaneEnabled() const { return groundPlaneEnabled_; }
    void  setGroundPlaneEnabled(bool on) { groundPlaneEnabled_ = on; }
    glm::vec3 groundAlbedo() const { return groundAlbedo_; }
    void  setGroundAlbedo(const glm::vec3& a) { groundAlbedo_ = glm::clamp(a, glm::vec3(0.0f), glm::vec3(1.0f)); }

    // "RT Debug" view toggle (ImGui). Default off: with it off the RT pass
    // records nothing at all, so rendering is identical to pre-Phase-24.
    bool rtDebugEnabled() const      { return rtDebugEnabled_; }
    void setRtDebugEnabled(bool on)  { rtDebugEnabled_ = on; }

    // "Shadows: Shadow map / Ray traced" (Lighting window). Default off =
    // shadow map. Only takes effect when rt().shadowsAvailable().
    bool rtShadowsEnabled() const     { return rtShadowsEnabled_; }
    void setRtShadowsEnabled(bool on) { rtShadowsEnabled_ = on; }

    // Debug: tint pixels where sceneShadow() fell back from RT to the
    // shadow map (SceneData.shadowParams.w = 2). Only matters while RT
    // shadows are active.
    bool rtShadowFallbackDebug() const     { return rtShadowFallbackDebug_; }
    void setRtShadowFallbackDebug(bool on) { rtShadowFallbackDebug_ = on; }

    // Phase 26 - "Indirect diffuse: IBL irradiance / Ray traced (1 bounce)"
    // (Lighting window). Only takes effect when
    // rt().giAvailable(). Default off.
    bool rtGiEnabled() const       { return rtGiEnabled_; }
    void setRtGiEnabled(bool on)   { rtGiEnabled_ = on; }
    // Bounce rays per pixel per frame (denoised by Phase 27's GiDenoiser).
    int  rtGiRaysPerPixel() const  { return rtGiRaysPerPixel_; }
    void setRtGiRaysPerPixel(int n) { rtGiRaysPerPixel_ = glm::clamp(n, 1, 16); }
    // Debug: tint pixels where sceneIrradiance() fell back from RT GI to
    // the irradiance cubemap (SceneData.lightDirection.w = 2).
    bool rtGiFallbackDebug() const     { return rtGiFallbackDebug_; }
    void setRtGiFallbackDebug(bool on) { rtGiFallbackDebug_ = on; }
    // Phase 27 - RT GI denoiser (Lighting window). View: 0 Final,
    // 1 Temporal only, 2 Raw, 3 History length, 4 Variance (GiDenoiseSettings).
    bool rtGiDenoise() const              { return rtGiDenoise_; }
    void setRtGiDenoise(bool on)          { rtGiDenoise_ = on; }
    int  rtGiDenoiseView() const          { return rtGiDenoiseView_; }
    void setRtGiDenoiseView(int v)        { rtGiDenoiseView_ = glm::clamp(v, 0, 4); }
    int  rtGiAtrousIterations() const     { return rtGiAtrousIterations_; }
    void setRtGiAtrousIterations(int n)   { rtGiAtrousIterations_ = glm::clamp(n, 1, 5); }

private:
    glm::vec3             lightDirection_ = glm::normalize(glm::vec3(-0.4f, -1.0f, -0.3f));
    glm::vec3             lightColor_     = glm::vec3(1.0f, 1.0f, 1.0f);
    float                 lightIntensity_ = 3.0f;
    float                 shadowBias_     = 0.002f;

    // Screen-space LOD thresholds, in projected pixels (see accessor
    // comments above). lod1ScreenSize_'s default was chosen to roughly
    // match the old flat 12.0 world-space distance constant at typical
    // grid-viewing ranges; lod2ScreenSize_'s literal here is just a
    // placeholder - VulkanContext::initSceneData() overwrites it with a
    // mesh-detail-derived value (lod1ScreenSize * lod2DetailRatio()) once
    // the LOD meshes' triangle counts are known (see
    // docs/TECHNICAL_NOTES.md §40).
    float                 lod1ScreenSize_ = 120.0f;
    float                 lod2ScreenSize_ = 60.0f;

    // Transparency (§43) - see accessor comments above.
    float                 gridAlpha_ = 1.0f;
    bool                  transparencySortEnabled_ = true;

    // Master texture toggle (§44) - see accessor comment above. Default
    // off - existing behavior since Phase 8 milestone 2 was always-on,
    // so this is a deliberate, visible default change, not a no-op one.
    bool                  texturesEnabled_ = false;

    // Phase 23 M1/M2 - see accessor comments above.
    bool                  refractionEnabled_       = false;
    float                 refractionIOR_           = 1.5f;
    bool                  mixedMaterialsEnabled_   = false;
    uint32_t              materialStride_          = 3;

    // Phase 26 - see accessor comment above.
    bool                  groundPlaneEnabled_ = false;
    glm::vec3             groundAlbedo_ = glm::vec3(0.8f, 0.25f, 0.2f);   // red clay

    // Phase 24-26 RT toggles - see accessor comments above.
    bool                  rtDebugEnabled_ = false;
    bool                  rtShadowsEnabled_ = false;
    bool                  rtShadowFallbackDebug_ = false;
    bool                  rtGiEnabled_ = false;
    int                   rtGiRaysPerPixel_ = 4;
    bool                  rtGiFallbackDebug_ = false;
    bool                  rtGiDenoise_ = true;          // Phase 27
    int                   rtGiDenoiseView_ = 0;
    int                   rtGiAtrousIterations_ = 5;
};
