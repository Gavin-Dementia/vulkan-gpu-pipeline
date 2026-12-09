#include "vulkan/context/CullingResources.h"
#include "vulkan/culling/Frustum.h"
#include "vulkan/instance/InstanceData.h"
#include <glm/glm.hpp>

// Moved from VulkanContext::initCullingResources() (split step 3, see
// docs/TECHNICAL_NOTES.md section 51); same sizes, usage and memory flags.
void CullingResources::createBuffers(VkPhysicalDevice physical, VkDevice device,
                                     const void* initialObjects, VkDeviceSize objectsSize,
                                     uint32_t instanceCount, uint32_t clusterCount,
                                     uint32_t shadowIndexCount)
{
    objSize_ = objectsSize;

    // VERTEX_BUFFER_BIT alongside STORAGE_BUFFER_BIT: the shadow pass
    // (FrameRenderer.cpp) binds this same buffer directly as its
    // per-instance vertex input, reusing culling.comp's per-frame
    // bounding-sphere data instead of a separate buffer - see
    // docs/architecture/overview.md's shadow mapping notes.
    objectBuffer_.create(
        physical, device, objSize_,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    );
    objectBuffer_.upload(device, initialObjects, objSize_);

    // Output buffers sized for worst case: all instances visible (the
    // per-LOD ones are created by VulkanContext with the same sizes).
    visibleInstanceSize_ = sizeof(InstanceData) * instanceCount;
    indirectDrawSize_    = sizeof(DrawIndirectCommand);

    // Frustum buffer: 6 planes + cameraPos + lodParams = 8 vec4 = 128 bytes
    frustumSize_ = sizeof(FrustumPlanes);

    frustumBuffer_.create(
        physical, device, frustumSize_,
        VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    );

    // Shadow pass's light-frustum-culled instance set - same shapes as a
    // single LOD's {visibleInstanceBuffer, indirectDrawBuffer}, plus
    // its own frustum UBO (only planes[6] is used - camera pos/lodParams
    // are meaningless for the light, but reusing FrustumPlanes keeps the
    // std140 layout identical to the camera frustum's, no separate GLSL
    // struct needed). Sized for worst case (all instances visible),
    // indexed by LOD0's mesh - the shadow pass always draws LOD0 geometry
    // regardless of camera distance.
    shadowVisibleInstanceBuffer_.create(
        physical, device, visibleInstanceSize_,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    );
    shadowIndirectDrawBuffer_.create(physical, device, shadowIndexCount);
    lightFrustumBuffer_.create(
        physical, device, frustumSize_,
        VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    );

    // Hierarchical culling (coarse pass) - one bounding sphere per
    // cluster, re-uploaded every frame from the CPU (see
    // VulkanContext::updateInstanceSimulation()), plus the coarse
    // shader's two output flag buffers. HOST_VISIBLE like every other
    // compute SSBO in this codebase, not DEVICE_LOCAL - the two flag
    // buffers are also read back on the CPU every frame for the "GPU
    // Culling Stats" ImGui counts, same safe post-fence-wait readback
    // FrameRenderer.cpp already uses for the LOD visible counts.
    clusterBufferSize_  = sizeof(glm::vec4) * clusterCount;
    clusterVisibleSize_ = sizeof(uint32_t) * clusterCount;

    clusterBuffer_.create(
        physical, device, clusterBufferSize_,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    );
    clusterVisibleCameraBuffer_.create(
        physical, device, clusterVisibleSize_,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    );
    clusterVisibleLightBuffer_.create(
        physical, device, clusterVisibleSize_,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
    );
}

void CullingResources::createPipelines(VkDevice device, const CullingLodBuffers& lods)
{
    computeDescriptor_.create(
        device,
        objectBuffer_.get(),
        lods.visible, lods.indirect,
        lods.visibleSpecial, lods.indirectSpecial,
        frustumBuffer_.get(),
        shadowVisibleInstanceBuffer_.get(),
        shadowIndirectDrawBuffer_.get(),
        lightFrustumBuffer_.get(),
        clusterBuffer_.get(),
        clusterVisibleCameraBuffer_.get(),
        clusterVisibleLightBuffer_.get(),
        objSize_, visibleInstanceSize_,
        indirectDrawSize_, frustumSize_,
        clusterBufferSize_, clusterVisibleSize_
    );

    computePipeline_.create(
        device, computeDescriptor_.layout(),
        "shaders/compiled/culling.comp.spv");
    computePipelineCoarse_.create(
        device, computeDescriptor_.layout(),
        "shaders/compiled/cullingCoarse.comp.spv");
    // Transparency back-to-front sort (section 43) - shares
    // computeDescriptor_'s set/layout like computePipelineCoarse_ does;
    // dispatched by GPUCullingPass right after the fine culling pass.
    sortPipeline_.create(
        device, computeDescriptor_.layout(),
        "shaders/compiled/sortInstances.comp.spv");
}

// Same order VulkanContext::cleanup() used before the split.
void CullingResources::destroy(VkDevice device)
{
    computePipeline_.destroy(device);
    computePipelineCoarse_.destroy(device);
    sortPipeline_.destroy(device);
    computeDescriptor_.destroy(device);
    frustumBuffer_.destroy(device);
    objectBuffer_.destroy(device);
    lightFrustumBuffer_.destroy(device);
    shadowIndirectDrawBuffer_.destroy(device);
    shadowVisibleInstanceBuffer_.destroy(device);
    clusterBuffer_.destroy(device);
    clusterVisibleCameraBuffer_.destroy(device);
    clusterVisibleLightBuffer_.destroy(device);
}
