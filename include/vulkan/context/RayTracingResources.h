#pragma once

#include <array>
#include <vulkan/vulkan.h>
#include "vulkan/device/VulkanDevice.h"
#include "vulkan/buffer/VulkanBuffer.h"
#include "vulkan/raytracing/VulkanAccelerationStructure.h"
#include "vulkan/raytracing/VulkanRtImage.h"
#include "vulkan/raytracing/RayTracingDescriptor.h"
#include "vulkan/raytracing/VulkanRayTracingPipeline.h"
#include "vulkan/raytracing/GiDenoiser.h"

// Ray tracing resources (VulkanContext split step 4 - see
// docs/TECHNICAL_NOTES.md section 51), owned by VulkanContext
// (VulkanContext::rt()). buildRtInstances() stays in VulkanContext: it
// maps scene state, settings and the ground plane to TLAS instances.
//
// Phase 24 - ray tracing. ready() is false whenever the GPU lacks RT (or
// RENDERER_DISABLE_RT=1), in which case none of the RT objects below
// exist and nothing may touch them - except the two output images, which
// are created unconditionally (createImages()) because they are also the
// IBL descriptor set's bindings 3/4 (Phase 25/26).
//
// Creation is spread over VulkanContext's init, at the points the
// members were created before the split:
//   createImages()  - initEnvironment(), before the IBL descriptor set
//   buildBlas(lod)  - initSceneData()'s LOD loop (mesh counts in scope)
//   create()        - end of the LOD/ground-plane setup, RT only
class RayTracingResources
{
public:
    void createImages(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                      uint32_t width, uint32_t height);
    // Resize: destroy + create each image at the new size. The caller
    // then refreshes the IBL bindings 3/4 and, with RT, writeDescriptors().
    void recreateImages(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                        uint32_t width, uint32_t height);

    void buildBlas(int lod, const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                   VkDeviceAddress vertexAddress, uint32_t vertexCount,
                   VkDeviceAddress indexAddress, uint32_t indexCount);

    // TLAS, geometry table, descriptor sets (written once here), debug/
    // shadow/GI pipelines (shadow and GI only if the push-constant limit
    // allows), then ready() = true. env/irr are the IBL environment and
    // irradiance cubemaps the RT shaders sample.
    // Phase 27 - pool/queue create the denoiser's images (GiDenoiser).
    void create(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                uint32_t maxInstances,
                const std::array<RtGeometryEntry, kRtGeometryEntries>& geometry,
                VkImageView envView, VkSampler envSampler,
                VkImageView irrView, VkSampler irrSampler);

    // Points both frame slots' RT sets at the current TLAS / images /
    // tables. Called once from create() and again whenever the RT images
    // are recreated.
    void writeDescriptors(VkDevice device,
                          VkImageView envView, VkSampler envSampler,
                          VkImageView irrView, VkSampler irrSampler);

    void destroy(const VulkanDevice& device);

    bool ready() const { return ready_; }
    // Phase 25 - RT shadows are available only when ready() and the
    // shadow pipeline could be created (its 144-byte push constant needs
    // maxPushConstantsSize > the guaranteed 128).
    bool shadowsAvailable() const { return ready_ && shadowPipelineReady_; }
    // Phase 26 - "Indirect diffuse: IBL irradiance / Ray traced (1 bounce)"
    // (Lighting window). Available only when ready() and the GI pipeline
    // could be created (its 192-byte push constant needs
    // maxPushConstantsSize above the guaranteed 128). The toggles
    // themselves (RT debug/shadows/GI) are in RenderSettings.
    bool giAvailable() const      { return ready_ && giPipelineReady_; }

    VulkanTlas&               tlas()           { return tlas_; }
    const VulkanBlas&         blas(int lod) const { return blas_[lod]; }
    VulkanRtImage&            image()          { return image_; }
    RayTracingDescriptor&     descriptor()     { return descriptor_; }
    VulkanRayTracingPipeline& debugPipeline()  { return debugPipeline_; }
    VulkanRayTracingPipeline& shadowPipeline() { return shadowPipeline_; }
    // Phase 26 - one-bounce diffuse GI output (rgb = indirect irradiance,
    // a = primary hit distance). Like image(), it exists with or without
    // RT (IBL set binding 4).
    VulkanRtImage&            giImage()        { return giImage_; }
    VulkanRayTracingPipeline& giPipeline()     { return giPipeline_; }
    // Phase 27 - owns the raw GI image (RT binding 3) and the compute chain
    // that writes giImage(). Exists only when ready().
    GiDenoiser&               denoiser()       { return denoiser_; }
    // Phase 27 - per frame slot, HOST_VISIBLE|HOST_COHERENT (RT binding 6).
    VulkanBuffer&             motionBuffer(uint32_t slot) { return motionBuffers_[slot]; }

private:
    // Phase 24 - one BLAS per LOD mesh (built once), one per-frame-slot
    // TLAS. Only created when the device supports RT.
    std::array<VulkanBlas, 3> blas_;
    VulkanTlas                tlas_;
    VulkanRtImage             image_;            // sized to the scene color target
    RayTracingDescriptor      descriptor_;
    VulkanRayTracingPipeline  debugPipeline_;
    VulkanRayTracingPipeline  shadowPipeline_;   // Phase 25
    VulkanRtImage             giImage_;          // Phase 26, sized to the scene color target
    VulkanRayTracingPipeline  giPipeline_;       // Phase 26
    GiDenoiser                denoiser_;         // Phase 27, RT only
    std::array<VulkanBuffer, VulkanTlas::kSlots> motionBuffers_;   // Phase 27, RT only
    bool                      giPipelineReady_ = false;
    bool                      shadowPipelineReady_ = false;
    // Phase 25 - RtGeometryEntry[kRtGeometryEntries] (LOD + ground plane
    // vertex/index device addresses), RT set binding 2.
    // HOST_VISIBLE|HOST_COHERENT, written once.
    VulkanBuffer              geometryTable_;
    bool                      ready_ = false;
};
