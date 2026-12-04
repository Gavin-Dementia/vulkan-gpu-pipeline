#pragma once

#include <vulkan/vulkan.h>
#include <array>
#include <vector>

#include "vulkan/buffer/VulkanBuffer.h"

class VulkanDevice;

// Phase 24 - bottom-level acceleration structure for one mesh. Built once
// at startup (meshes never change); OPAQUE geometry, PREFER_FAST_TRACE.
// Vertex layout is the codebase's own `Vertex` (position is the first
// field, stride sizeof(Vertex)).
class VulkanBlas
{
public:
    void build(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
               VkDeviceAddress vertexAddr, uint32_t vertexCount,
               VkDeviceAddress indexAddr, uint32_t indexCount);

    VkDeviceAddress address() const { return address_; }
    uint32_t triangleCount() const { return triangleCount_; }

    void destroy(const VulkanDevice& device);

private:
    VkAccelerationStructureKHR as_ = VK_NULL_HANDLE;
    VulkanBuffer buffer_;
    VkDeviceAddress address_ = 0;
    uint32_t triangleCount_ = 0;
};

// Phase 24 - top-level acceleration structure, fully rebuilt every frame
// (PREFER_FAST_BUILD) from the CPU-simulated instance transforms.
//
// One TLAS + instance buffer + scratch buffer per frame-in-flight slot:
// the CPU writes slot N+1's instance data while the GPU may still be
// tracing against slot N's TLAS, so nothing here can be shared across
// slots. kSlots must match FrameRenderer's MAX_FRAMES.
class VulkanTlas
{
public:
    static constexpr uint32_t kSlots = 2;

    // maxInstances sizes every slot's buffers once; recordBuild() may then
    // use any instance count <= maxInstances (e.g. 343 grid instances,
    // +1 while the projectile is active).
    void create(const VulkanDevice& device, uint32_t maxInstances);

    // Uploads `instances` into this slot's (persistently mapped) instance
    // buffer and records the build into `cmd`. The caller owns the
    // AS-build -> ray-tracing-shader barrier after it.
    void recordBuild(VkCommandBuffer cmd, uint32_t frameSlot,
                     const std::vector<VkAccelerationStructureInstanceKHR>& instances);

    VkAccelerationStructureKHR handle(uint32_t frameSlot) const { return slots_[frameSlot].as; }
    uint32_t lastInstanceCount() const { return lastInstanceCount_; }

    void destroy(const VulkanDevice& device);

private:
    struct Slot
    {
        VkAccelerationStructureKHR as = VK_NULL_HANDLE;
        VulkanBuffer asBuffer;
        VulkanBuffer instanceBuffer;   // HOST_VISIBLE | HOST_COHERENT, persistently mapped
        VulkanBuffer scratchBuffer;
        VkDeviceAddress instanceAddr = 0;
        VkDeviceAddress scratchAddr  = 0;   // already aligned
    };

    const VulkanDevice* device_ = nullptr;
    std::array<Slot, kSlots> slots_{};
    uint32_t maxInstances_ = 0;
    uint32_t lastInstanceCount_ = 0;
};
