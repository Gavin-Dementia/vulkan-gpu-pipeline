#include "vulkan/resource/GroundPlane.h"

#include <vector>

#include "vulkan/device/VulkanDevice.h"
#include "vulkan/instance/InstanceData.h"
#include "vulkan/lighting/SceneData.h"
#include "vulkan/texture/Material.h"

void GroundPlane::create(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                         VkBufferUsageFlags meshUsage, Material& material,
                         VkBuffer sceneDataBuffer, VkImageView shadowView, VkSampler shadowSampler)
{
    // Quad in the y = 0 plane (the height comes from the instance buffer /
    // TLAS transform, the same split the grid uses), normal +y. Winding
    // doesn't matter: pipeline_ has cullMode NONE and the TLAS instances
    // set TRIANGLE_FACING_CULL_DISABLE.
    const float e = kGroundHalfExtent;
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    std::vector<Vertex> vertices = {
        { glm::vec3(-e, 0.0f, -e), up, glm::vec2(0.0f, 0.0f) },
        { glm::vec3( e, 0.0f, -e), up, glm::vec2(1.0f, 0.0f) },
        { glm::vec3( e, 0.0f,  e), up, glm::vec2(1.0f, 1.0f) },
        { glm::vec3(-e, 0.0f,  e), up, glm::vec2(0.0f, 1.0f) },
    };
    std::vector<uint32_t> indices = { 0, 2, 1, 0, 3, 2 };

    vertexBuffer_.create(device.getPhysical(), device.get(), pool, queue, vertices, meshUsage);
    indexBuffer_.create(device.getPhysical(), device.get(), pool, queue, indices, meshUsage);

    InstanceData inst{ glm::vec4(0.0f, kGroundY, 0.0f, 0.0f) };
    instanceBuffer_.create(device.getPhysical(), device.get(), sizeof(InstanceData),
                           VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                           VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    instanceBuffer_.upload(device.get(), &inst, sizeof(InstanceData));

    uniformBuffer_.create(device.getPhysical(), device.get());
    descriptor_.create(device.get(), uniformBuffer_.get(), material,
                       sceneDataBuffer, shadowView, shadowSampler);

    if (device.rayTracingSupported())
    {
        blas_.build(device, pool, queue,
                    vertexBuffer_.deviceAddress(device.get()),
                    static_cast<uint32_t>(vertices.size()),
                    indexBuffer_.deviceAddress(device.get()),
                    static_cast<uint32_t>(indices.size()));
    }
}

void GroundPlane::destroy(const VulkanDevice& device)
{
    blas_.destroy(device);
    descriptor_.destroy(device.get());
    uniformBuffer_.destroy(device.get());
    instanceBuffer_.destroy(device.get());
    indexBuffer_.destroy(device.get());
    vertexBuffer_.destroy(device.get());
}

void GroundPlane::record(VkCommandBuffer cmd, VkDevice device, VkPipelineLayout layout,
                         const glm::mat4& view, const glm::mat4& proj, const glm::vec3& albedo)
{
    UBOData ubo{};
    ubo.model = glm::mat4(1.0f);
    ubo.view  = view;
    ubo.proj  = proj;
    uniformBuffer_.update(device, ubo);

    VkDescriptorSet ds = descriptor_.set();
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &ds, 0, nullptr);

    // Rough, flat dielectric: metallic 0, roughness 0.9, no texture maps
    // (z = 0), IOR unused by the opaque pipeline.
    MaterialPushConstants mat{
        glm::vec4(albedo, 1.0f),
        glm::vec4(0.0f, 0.9f, 0.0f, 1.0f) };
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT,
                       0, sizeof(MaterialPushConstants), &mat);

    vertexBuffer_.bind(cmd);
    indexBuffer_.bind(cmd);
    VkBuffer inst = instanceBuffer_.get();
    VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 1, 1, &inst, &offset);

    vkCmdDrawIndexed(cmd, indexBuffer_.indexCount(), 1, 0, 0, 0);
}
