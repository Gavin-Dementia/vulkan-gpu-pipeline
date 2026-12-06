#pragma once

#include <vulkan/vulkan.h>
#include <glm/glm.hpp>
#include "vulkan/device/VulkanDevice.h"
#include "vulkan/texture/VulkanCubemap.h"
#include "vulkan/texture/VulkanBRDFLut.h"
#include "vulkan/descriptor/CubeSamplerDescriptor.h"
#include "vulkan/descriptor/IBLDescriptor.h"

// Image-based lighting resources (VulkanContext split step 3 - see
// docs/TECHNICAL_NOTES.md section 51), owned by VulkanContext
// (VulkanContext::ibl()). The live skybox *pipeline* is not here: its
// viewport is baked in, so it stays in VulkanContext with the other
// three viewport-baked pipelines that resizeSceneTarget() rebuilds.
//
// IBL Milestone 1 (see docs/TECHNICAL_NOTES.md section 33) - a
// procedurally baked environment cubemap, sampled by the live skybox
// draw (GeometryPass in FrameRenderer.cpp), the irradiance convolution
// (M2), and the specular prefilter (M3).
//
// IBL Milestone 2 (section 34) - cosine-weighted diffuse irradiance,
// convolved from the environment cubemap once at startup.
//
// IBL Milestone 3 (section 35) - GGX-importance-sampled prefiltered
// specular radiance (5 mips, one per roughness band) + the BRDF
// integration LUT, Karis's split-sum specular IBL approximation.
// descriptor() bundles the irradiance cubemap (M2) + prefiltered cubemap
// + BRDF LUT (M3) into one set, bound as descriptor set 1 on the main
// graphics pipelines - shared by the grid and the projectile, since
// ambient lighting is scene-wide, not per-material. Bindings 3/4 hold
// VulkanContext's RT shadow/GI images (Phase 25/26), refreshed through
// descriptor().updateRtImages() whenever the scene target is resized.
class IblResources
{
public:
    // Creates the environment cubemap + skybox descriptor, irradiance
    // cubemap, prefiltered cubemap and BRDF LUT, and bakes all four in one
    // one-shot command buffer, using locally-scoped render passes/
    // framebuffers/pipelines destroyed before it returns. lightDirection
    // places the sun disk (baked once - a later light change does not
    // move it).
    void bake(VulkanDevice& device, VkCommandPool pool, const glm::vec3& lightDirection);

    // The IBL descriptor set; needs the RT images, which VulkanContext
    // creates between bake() and this call.
    void createDescriptor(VkDevice device,
                          VkImageView rtView, VkSampler rtSampler,
                          VkImageView giView, VkSampler giSampler);

    void destroy(VkDevice device);

    VulkanCubemap&         environmentCubemap() { return environmentCubemap_; }
    CubeSamplerDescriptor& skyboxDescriptor()   { return skyboxDescriptor_; }
    VulkanCubemap&         irradianceCubemap()  { return irradianceCubemap_; }
    VulkanCubemap&         prefilteredCubemap() { return prefilteredCubemap_; }
    VulkanBRDFLut&         brdfLut()            { return brdfLut_; }
    IBLDescriptor&         descriptor()         { return iblDescriptor_; }

private:
    VulkanCubemap          environmentCubemap_;
    CubeSamplerDescriptor  skyboxDescriptor_;
    VulkanCubemap          irradianceCubemap_;
    VulkanCubemap          prefilteredCubemap_;
    VulkanBRDFLut          brdfLut_;
    IBLDescriptor          iblDescriptor_;
};
