#pragma once

#include <vulkan/vulkan.h>
#include <glm/glm.hpp>

#include "vulkan/buffer/IndexBuffer.h"
#include "vulkan/buffer/UniformBuffer.h"
#include "vulkan/buffer/VertexBuffer.h"
#include "vulkan/buffer/VulkanBuffer.h"
#include "vulkan/descriptor/VulkanDescriptor.h"
#include "vulkan/raytracing/VulkanAccelerationStructure.h"

class VulkanDevice;
class Material;

// Phase 26 - static ground quad under the grid, so ray-traced bounce light
// has a large colored surface to bounce off (floating monkeys against open
// sky show almost no color bleeding). Toggleable, default off (see
// VulkanContext::groundPlaneEnabled()), so default rendering is unchanged.
//
// Raster: drawn with the opaque pipeline_ right after the skybox, never
// culled, and NOT drawn into the shadow map - it only receives shadows
// (drawing it there would just self-shadow it). Same separate-UBO +
// descriptor pattern as the projectile: one mutable UBO can't hold two
// model matrices for two draws recorded in the same command buffer.
//
// RT: its own BLAS (4 vertices / 2 triangles), geometry-table entry 3,
// TLAS instance index OBJECT_COUNT + 1 (see VulkanContext::buildRtInstances()).
class GroundPlane
{
public:
    // Grid rest formation spans y in [-9, 9] (7 rows, spacing 3) and a
    // monkey is about one unit in radius, so -11 sits just under the
    // bottom row with a little margin.
    static constexpr float kGroundY          = -11.0f;
    static constexpr float kGroundHalfExtent = 40.0f;

    // meshUsage: the same extra usage bits the LOD meshes get (RT build
    // input + device address + storage with RT, 0 without). The BLAS is
    // built only when the device supports RT.
    void create(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                VkBufferUsageFlags meshUsage, Material& material,
                VkBuffer sceneDataBuffer, VkImageView shadowView, VkSampler shadowSampler);
    void destroy(const VulkanDevice& device);

    // Updates the plane's own UBO (identity model), binds its set 0,
    // pushes its flat material (no textures), binds mesh + instance
    // buffer and draws. The caller binds the pipeline and IBL set 1.
    void record(VkCommandBuffer cmd, VkDevice device, VkPipelineLayout layout,
                const glm::mat4& view, const glm::mat4& proj, const glm::vec3& albedo);

    VertexBuffer& vertexBuffer() { return vertexBuffer_; }
    IndexBuffer&  indexBuffer()  { return indexBuffer_; }
    uint32_t vertexCount() const { return vertexBuffer_.vertexCount(); }
    uint32_t indexCount()  const { return indexBuffer_.indexCount(); }

    // 0 without RT.
    VkDeviceAddress blasAddress() const { return blas_.address(); }

private:
    VertexBuffer     vertexBuffer_;
    IndexBuffer      indexBuffer_;
    VulkanBuffer     instanceBuffer_;   // one InstanceData{ (0, kGroundY, 0, 0) }
    UniformBuffer    uniformBuffer_;
    VulkanDescriptor descriptor_;
    VulkanBlas       blas_;             // never built without RT; destroy() is then a no-op
};
