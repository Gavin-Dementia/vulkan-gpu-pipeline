#pragma once

#include <array>
#include <vulkan/vulkan.h>
#include "vulkan/buffer/VulkanBuffer.h"
#include "vulkan/buffer/IndirectDrawBuffer.h"
#include "vulkan/descriptor/ComputeDescriptor.h"
#include "vulkan/pipeline/VulkanComputePipeline.h"

// Per-LOD culling outputs the compute descriptor set binds. The buffers
// themselves stay in VulkanContext's LODMesh entries (they are the
// geometry pass's per-instance vertex input); only their handles come
// here.
struct CullingLodBuffers
{
    std::array<VkBuffer, 3> visible;
    std::array<VkBuffer, 3> indirect;
    // Phase 23 M2 - "special"-material sibling buffer handles.
    std::array<VkBuffer, 3> visibleSpecial;
    std::array<VkBuffer, 3> indirectSpecial;
};

// GPU culling resources (VulkanContext split step 3 - see
// docs/TECHNICAL_NOTES.md section 51), owned by VulkanContext
// (VulkanContext::culling()): the per-instance object buffer, the camera
// and light frustum UBOs, the shadow pass's light-culled instance set,
// the hierarchical-culling cluster buffers, the compute descriptor set
// and the three compute pipelines (fine cull, coarse cluster cull,
// transparency sort) that share it.
//
// Two-phase creation: createBuffers() first, then VulkanContext creates
// the per-LOD visible/indirect buffers, then createPipelines() binds
// everything into the compute descriptor set.
class CullingResources
{
public:
    // initialObjects: objectsSize bytes of culling.comp's ObjectData
    // (bounding sphere + material flags per instance). instanceCount and
    // clusterCount size the worst-case output buffers; shadowIndexCount
    // is LOD0's index count (the shadow pass always draws LOD0).
    void createBuffers(VkPhysicalDevice physical, VkDevice device,
                       const void* initialObjects, VkDeviceSize objectsSize,
                       uint32_t instanceCount, uint32_t clusterCount,
                       uint32_t shadowIndexCount);
    void createPipelines(VkDevice device, const CullingLodBuffers& lods);
    void destroy(VkDevice device);

    // Shared by the fine culling pass (camera + light frustum) and,
    // with VERTEX_BUFFER_BIT, bound directly as the shadow pass's
    // per-instance vertex input.
    VulkanBuffer&          objectBuffer()      { return objectBuffer_; }
    VulkanBuffer&          frustumBuffer()     { return frustumBuffer_; }
    ComputeDescriptor&     computeDescriptor() { return computeDescriptor_; }
    VulkanComputePipeline& computePipeline()   { return computePipeline_; }
    // Coarse cluster-culling pass - see "Hierarchical / multi-pass GPU
    // culling" in docs/architecture/overview.md. Shares computeDescriptor_'s set/layout
    // with computePipeline_ (the fine pass) - both dispatches happen back
    // to back inside GPUCullingPass in FrameRenderer.cpp.
    VulkanComputePipeline& computePipelineCoarse() { return computePipelineCoarse_; }
    // Back-to-front sort of each LOD bucket's compacted visible-instance
    // list, keyed on the camera distance culling.comp writes into
    // InstanceData.position.w - see sortInstances.comp and
    // docs/TECHNICAL_NOTES.md section 43. Shares computeDescriptor_'s
    // set/layout like computePipelineCoarse_ does; dispatched by
    // GPUCullingPass right after the fine pass, only when
    // transparencySortEnabled() and gridAlpha() < 1.0 (a no-op, unreached
    // dispatch otherwise).
    VulkanComputePipeline& sortPipeline()       { return sortPipeline_; }

    // Hierarchical culling's per-frame cluster bounding spheres (CPU-
    // aggregated from scene().positions() in
    // VulkanContext::updateInstanceSimulation(), same "recompute +
    // reupload every frame" discipline objectBuffer_ already uses) and
    // the coarse pass's two output flag buffers.
    VulkanBuffer&          clusterBuffer()              { return clusterBuffer_; }
    VulkanBuffer&          clusterVisibleCameraBuffer() { return clusterVisibleCameraBuffer_; }
    VulkanBuffer&          clusterVisibleLightBuffer()  { return clusterVisibleLightBuffer_; }

    // Light-frustum culling for the shadow pass - same shared
    // objectBuffer_/culling.comp dispatch as the camera path, just a
    // second independent 6-plane test (light frustum, not camera frustum)
    // whose survivors get compacted into their own buffer/indirect-draw
    // pair, mirroring the {visibleInstanceBuffer, indirectDrawBuffer}
    // shape the LODs already use. See "Shadow mapping" in
    // docs/architecture/overview.md.
    VulkanBuffer&          shadowVisibleInstanceBuffer() { return shadowVisibleInstanceBuffer_; }
    IndirectDrawBuffer&    shadowIndirectDrawBuffer()    { return shadowIndirectDrawBuffer_; }
    VulkanBuffer&          lightFrustumBuffer()          { return lightFrustumBuffer_; }

private:
    VulkanBuffer          objectBuffer_;
    ComputeDescriptor     computeDescriptor_;
    VulkanComputePipeline computePipeline_;
    VulkanComputePipeline computePipelineCoarse_;
    VulkanComputePipeline sortPipeline_;
    VulkanBuffer          frustumBuffer_;

    VulkanBuffer          clusterBuffer_;
    VulkanBuffer          clusterVisibleCameraBuffer_;
    VulkanBuffer          clusterVisibleLightBuffer_;

    VulkanBuffer          shadowVisibleInstanceBuffer_;
    IndirectDrawBuffer    shadowIndirectDrawBuffer_;
    VulkanBuffer          lightFrustumBuffer_;

    // Binding ranges computeDescriptor_ needs; set by createBuffers().
    VkDeviceSize objSize_            = 0;
    VkDeviceSize visibleInstanceSize_ = 0;
    VkDeviceSize indirectDrawSize_   = 0;
    VkDeviceSize frustumSize_        = 0;
    VkDeviceSize clusterBufferSize_  = 0;
    VkDeviceSize clusterVisibleSize_ = 0;
};
