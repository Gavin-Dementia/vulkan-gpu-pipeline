#pragma once

#include <vulkan/vulkan.h>
#include <array>
#include <glm/glm.hpp>

// Phase 25 - device addresses of one mesh's vertex/index buffers, read by
// rtShadow.rchit through GL_EXT_buffer_reference (as uvec2 pairs, so no
// shaderInt64 is needed).
struct RtGeometryEntry
{
    VkDeviceAddress vertexAddr;
    VkDeviceAddress indexAddr;
};
static_assert(sizeof(RtGeometryEntry) == 16, "RtGeometryEntry must match the GLSL std430 layout");

// Geometry-table entries: 0..2 = LOD0..2 meshes, 3 = ground plane (Phase
// 26). Indexed by instanceCustomIndex bits 16-17, so 4 is also the max.
constexpr uint32_t kRtGeometryEntries = 4;

// Phase 27 - TLAS instance ids (instanceCustomIndex bits 0-15): grid
// 0..342, projectile 343, ground plane 344 (VulkanContext::buildRtInstances()).
constexpr uint32_t kRtMotionInstances = 345;

// Phase 27 - previous-frame camera and instance transforms, RT binding 6
// (rtGI.rgen reprojects each primary hit with them). Must match the
// std430 Motion block in rtGI.rgen.
struct RtMotionData
{
    glm::mat4 prevViewProj;
    glm::vec4 prevCamPos;
    glm::mat4 prevModel[kRtMotionInstances];
};
static_assert(sizeof(RtMotionData) == 64 + 16 + 64 * kRtMotionInstances, "RtMotionData must match std430");

// Everything the RT set points at (Phase 26 - replaces a positional
// parameter list that had grown to 11 arguments).
struct RtDescriptorResources
{
    VkAccelerationStructureKHR tlas          = VK_NULL_HANDLE;
    VkImageView                rtView        = VK_NULL_HANDLE;   // binding 1
    VkBuffer                   geometryTable = VK_NULL_HANDLE;   // binding 2
    VkDeviceSize               geometrySize  = 0;
    VkImageView                giView        = VK_NULL_HANDLE;   // binding 3
    VkImageView                envView       = VK_NULL_HANDLE;   // binding 4
    VkSampler                  envSampler    = VK_NULL_HANDLE;
    VkImageView                irrView       = VK_NULL_HANDLE;   // binding 5
    VkSampler                  irrSampler    = VK_NULL_HANDLE;
    VkBuffer                   motionBuffer  = VK_NULL_HANDLE;   // binding 6 (Phase 27), per slot
    VkImageView                surfaceView   = VK_NULL_HANDLE;   // binding 7 (Phase 27)
    VkImageView                motionView    = VK_NULL_HANDLE;   // binding 8 (Phase 27)
};

// Phase 24 - the ray tracing pipeline's set 0:
//   binding 0 = TLAS (VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR)
//   binding 1 = RT output storage image (GENERAL layout) - debug colors
//               or, Phase 25, RT shadow visibility/distance
//   binding 2 = geometry table (Phase 25, STORAGE_BUFFER, closest-hit):
//               RtGeometryEntry[kRtGeometryEntries], indexed by
//               (gl_InstanceCustomIndexEXT >> 16) & 3
//   binding 3 = GI output storage image (Phase 26, GENERAL layout)
//   binding 4 = environment cubemap (Phase 26, raygen: bounce-ray miss)
//   binding 5 = irradiance cubemap (Phase 26, raygen: sky light at the
//               bounce point)
//   binding 6 = RtMotionData (Phase 27, STORAGE_BUFFER, raygen), per slot
//   binding 7 = denoiser surface image (Phase 27, GENERAL, raygen write)
//   binding 8 = denoiser motion image (Phase 27, GENERAL, raygen write)
// One set per frame-in-flight slot, because the TLAS is per slot (see
// VulkanTlas). Both sets point at the same output images.
class RayTracingDescriptor
{
public:
    static constexpr uint32_t kSlots = 2;   // == VulkanTlas::kSlots

    void create(VkDevice device);
    void update(VkDevice device, uint32_t slot, const RtDescriptorResources& res);
    void destroy(VkDevice device);

    VkDescriptorSetLayout layout() const { return layout_; }
    VkDescriptorSet set(uint32_t slot) const { return sets_[slot]; }

private:
    VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
    VkDescriptorPool      pool_   = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, kSlots> sets_{};
};
