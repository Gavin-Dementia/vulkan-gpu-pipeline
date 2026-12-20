#include "vulkan/context/RayTracingResources.h"
#include <iostream>

// Moved from VulkanContext (split step 4 - see docs/TECHNICAL_NOTES.md
// section 51): initEnvironment()'s / resizeSceneTarget()'s image
// creation, initSceneData()'s BLAS builds and RT setup,
// writeRtDescriptors() and cleanup()'s RT sequence. Statements
// unchanged; only member names and the IBL inputs became parameters.
// Vulkan object create order is unchanged too: the TLAS is now created
// after the caller's CPU-side geometry-table fill instead of before it,
// and no Vulkan object is created in between.

void RayTracingResources::createImages(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                                       uint32_t width, uint32_t height)
{
    // Phase 25 - created unconditionally (needs no RT extension: a plain
    // storage+sampled image), sized to the scene color target. Without RT
    // it just stays cleared and sceneShadow() never reads it.
    image_.create(device, pool, queue, width, height);
    // Phase 26 - GI image, same reasoning: without RT GI (or RT) it stays
    // cleared and sceneIrradiance() never reads it.
    giImage_.create(device, pool, queue, width, height);
}

void RayTracingResources::recreateImages(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                                         uint32_t width, uint32_t height)
{
    image_.destroy(device.get());
    image_.create(device, pool, queue, width, height);
    giImage_.destroy(device.get());
    giImage_.create(device, pool, queue, width, height);
    // Phase 27 - the denoiser follows the GI image's size (RT only).
    if (ready_)
        denoiser_.recreate(device, pool, queue, width, height, giImage_);
}

void RayTracingResources::buildBlas(int lod, const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                                    VkDeviceAddress vertexAddress, uint32_t vertexCount,
                                    VkDeviceAddress indexAddress, uint32_t indexCount)
{
    blas_[lod].build(device, pool, queue, vertexAddress, vertexCount, indexAddress, indexCount);
}

void RayTracingResources::create(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                                 uint32_t maxInstances,
                                 const std::array<RtGeometryEntry, kRtGeometryEntries>& geometry,
                                 VkImageView envView, VkSampler envSampler,
                                 VkImageView irrView, VkSampler irrSampler)
{
    tlas_.create(device, maxInstances);

    geometryTable_.create(device.getPhysical(), device.get(), sizeof(geometry),
                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    geometryTable_.upload(device.get(), geometry.data(), sizeof(geometry));

    // Phase 27 - before writeDescriptors(): binding 3 is its raw image.
    denoiser_.create(device, pool, queue, giImage_.extent().width, giImage_.extent().height, giImage_);
    for (auto& b : motionBuffers_)
    {
        b.create(device.getPhysical(), device.get(), sizeof(RtMotionData),
                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    }

    descriptor_.create(device.get());
    writeDescriptors(device.get(), envView, envSampler, irrView, irrSampler);
    debugPipeline_.create(device, descriptor_.layout(),
                          "shaders/compiled/rtDebug.rgen.spv",
                          { "shaders/compiled/rtDebug.rmiss.spv" },
                          "shaders/compiled/rtDebug.rchit.spv",
                          sizeof(RtCameraPush));

    // Phase 25 - RT shadows: miss 0 = primary miss, miss 1 = shadow
    // (occlusion) miss. RtShadowPush is 144 bytes, above the 128 every
    // implementation guarantees, so check the limit first.
    VkPhysicalDeviceProperties devProps{};
    vkGetPhysicalDeviceProperties(device.getPhysical(), &devProps);
    if (devProps.limits.maxPushConstantsSize >= sizeof(RtShadowPush))
    {
        shadowPipeline_.create(device, descriptor_.layout(),
                               "shaders/compiled/rtShadow.rgen.spv",
                               { "shaders/compiled/rtShadow.rmiss.spv",
                                 "shaders/compiled/rtShadowOcclusion.rmiss.spv" },
                               "shaders/compiled/rtShadow.rchit.spv",
                               sizeof(RtShadowPush));
        shadowPipelineReady_ = true;
    }
    else
    {
        std::cout << "[RT] shadows unavailable: push constant limit" << std::endl;
    }

    // Phase 26 - one-bounce diffuse GI. Reuses the shadow pipeline's
    // closest-hit (vertex fetch + material slot) and both its miss
    // shaders: miss 0 = primary/bounce miss (t = -1), miss 1 = shadow
    // (occlusion) miss.
    if (devProps.limits.maxPushConstantsSize >= sizeof(RtGiPush))
    {
        giPipeline_.create(device, descriptor_.layout(),
                           "shaders/compiled/rtGI.rgen.spv",
                           { "shaders/compiled/rtShadow.rmiss.spv",
                             "shaders/compiled/rtShadowOcclusion.rmiss.spv" },
                           "shaders/compiled/rtShadow.rchit.spv",
                           sizeof(RtGiPush));
        giPipelineReady_ = true;
    }
    else
    {
        std::cout << "[RT] GI unavailable: push constant limit" << std::endl;
    }
    ready_ = true;
    std::cout << "[RT] BLAS built: " << blas_[0].triangleCount() << " / "
              << blas_[1].triangleCount() << " / " << blas_[2].triangleCount()
              << " triangles\n";
}

void RayTracingResources::writeDescriptors(VkDevice device,
                                           VkImageView envView, VkSampler envSampler,
                                           VkImageView irrView, VkSampler irrSampler)
{
    RtDescriptorResources res{};
    res.rtView        = image_.view();
    res.geometryTable = geometryTable_.get();
    res.geometrySize  = kRtGeometryEntries * sizeof(RtGeometryEntry);
    res.giView        = denoiser_.raw().view();   // Phase 27: raygen writes the raw image
    res.envView       = envView;
    res.envSampler    = envSampler;
    res.irrView       = irrView;
    res.irrSampler    = irrSampler;
    res.surfaceView   = denoiser_.surface().view();
    res.motionView    = denoiser_.motion().view();
    for (uint32_t slot = 0; slot < VulkanTlas::kSlots; slot++)
    {
        res.tlas = tlas_.handle(slot);
        res.motionBuffer = motionBuffers_[slot].get();
        descriptor_.update(device, slot, res);
    }
}

// Same order VulkanContext::cleanup() used before the split. Safe without
// RT: every member's destroy() is a no-op on a never-created object, as
// it was when cleanup() called them directly.
void RayTracingResources::destroy(const VulkanDevice& device)
{
    denoiser_.destroy(device.get());
    for (auto& b : motionBuffers_)
        b.destroy(device.get());
    giPipeline_.destroy(device);
    giPipelineReady_ = false;
    shadowPipeline_.destroy(device);
    shadowPipelineReady_ = false;
    debugPipeline_.destroy(device);
    descriptor_.destroy(device.get());
    image_.destroy(device.get());
    giImage_.destroy(device.get());
    geometryTable_.destroy(device.get());
    tlas_.destroy(device);
    for (int i = 0; i < 3; i++)
        blas_[i].destroy(device);
    ready_ = false;
}
