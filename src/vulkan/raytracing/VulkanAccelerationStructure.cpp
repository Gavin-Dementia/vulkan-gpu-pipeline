#include "vulkan/raytracing/VulkanAccelerationStructure.h"

#include "vulkan/buffer/VertexBuffer.h"
#include "vulkan/device/VulkanDevice.h"

#include <stdexcept>

namespace
{
VkDeviceSize alignUp(VkDeviceSize v, VkDeviceSize a)
{
    return a ? (v + a - 1) & ~(a - 1) : v;
}

// Scratch buffer sized with alignment slack, returning the aligned address.
VkDeviceAddress createScratch(const VulkanDevice& device, VulkanBuffer& buf, VkDeviceSize size)
{
    const VkDeviceSize align =
        device.asProperties().minAccelerationStructureScratchOffsetAlignment;

    buf.create(device.getPhysical(), device.get(), size + align,
               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
               VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    return alignUp(buf.deviceAddress(device.get()), align);
}

VkAccelerationStructureKHR createAs(const VulkanDevice& device, VulkanBuffer& buf,
                                    VkDeviceSize size, VkAccelerationStructureTypeKHR type)
{
    buf.create(device.getPhysical(), device.get(), size,
               VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
               VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
               VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    VkAccelerationStructureCreateInfoKHR info{};
    info.sType  = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    info.buffer = buf.get();
    info.size   = size;
    info.type   = type;

    VkAccelerationStructureKHR as = VK_NULL_HANDLE;
    if (device.rt().createAccelerationStructure(device.get(), &info, nullptr, &as) != VK_SUCCESS)
        throw std::runtime_error("Failed to create acceleration structure");
    return as;
}
}

// ---------------------------------------------------------------- BLAS

void VulkanBlas::build(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                       VkDeviceAddress vertexAddr, uint32_t vertexCount,
                       VkDeviceAddress indexAddr, uint32_t indexCount)
{
    triangleCount_ = indexCount / 3;

    VkAccelerationStructureGeometryKHR geom{};
    geom.sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geom.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geom.flags        = VK_GEOMETRY_OPAQUE_BIT_KHR;

    auto& tri = geom.geometry.triangles;
    tri.sType                    = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    tri.vertexFormat             = VK_FORMAT_R32G32B32_SFLOAT;   // Vertex::position
    tri.vertexData.deviceAddress = vertexAddr;
    tri.vertexStride             = sizeof(Vertex);
    tri.maxVertex                = vertexCount - 1;
    tri.indexType                = VK_INDEX_TYPE_UINT32;
    tri.indexData.deviceAddress  = indexAddr;

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
    buildInfo.sType         = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    buildInfo.type          = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    buildInfo.flags         = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    buildInfo.mode          = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    buildInfo.geometryCount = 1;
    buildInfo.pGeometries   = &geom;

    VkAccelerationStructureBuildSizesInfoKHR sizes{};
    sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    device.rt().getBuildSizes(device.get(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                              &buildInfo, &triangleCount_, &sizes);

    as_ = createAs(device, buffer_, sizes.accelerationStructureSize,
                   VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR);

    VulkanBuffer scratch;
    buildInfo.dstAccelerationStructure  = as_;
    buildInfo.scratchData.deviceAddress = createScratch(device, scratch, sizes.buildScratchSize);

    VkAccelerationStructureBuildRangeInfoKHR range{};
    range.primitiveCount = triangleCount_;
    const VkAccelerationStructureBuildRangeInfoKHR* pRange = &range;

    // One-shot build, same blocking pattern as VertexBuffer::copyBuffer -
    // startup only, so the vkQueueWaitIdle stall doesn't matter.
    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandPool        = pool;
    allocInfo.commandBufferCount = 1;

    VkCommandBuffer cmd;
    vkAllocateCommandBuffers(device.get(), &allocInfo, &cmd);

    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &begin);
    device.rt().cmdBuild(cmd, 1, &buildInfo, &pRange);
    vkEndCommandBuffer(cmd);

    VkSubmitInfo submit{};
    submit.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers    = &cmd;
    vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE);
    vkQueueWaitIdle(queue);

    vkFreeCommandBuffers(device.get(), pool, 1, &cmd);
    scratch.destroy(device.get());

    VkAccelerationStructureDeviceAddressInfoKHR addrInfo{};
    addrInfo.sType                 = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
    addrInfo.accelerationStructure = as_;
    address_ = device.rt().getAddress(device.get(), &addrInfo);
}

void VulkanBlas::destroy(const VulkanDevice& device)
{
    if (as_ == VK_NULL_HANDLE)
        return;
    device.rt().destroyAccelerationStructure(device.get(), as_, nullptr);
    as_ = VK_NULL_HANDLE;
    buffer_.destroy(device.get());
}

// ---------------------------------------------------------------- TLAS

namespace
{
VkAccelerationStructureGeometryKHR instancesGeometry(VkDeviceAddress instanceAddr)
{
    VkAccelerationStructureGeometryKHR geom{};
    geom.sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    geom.flags        = VK_GEOMETRY_OPAQUE_BIT_KHR;
    geom.geometry.instances.sType              = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    geom.geometry.instances.arrayOfPointers    = VK_FALSE;
    geom.geometry.instances.data.deviceAddress = instanceAddr;
    return geom;
}
}

void VulkanTlas::create(const VulkanDevice& device, uint32_t maxInstances)
{
    device_ = &device;
    maxInstances_ = maxInstances;

    for (Slot& s : slots_)
    {
        s.instanceBuffer.create(
            device.getPhysical(), device.get(),
            sizeof(VkAccelerationStructureInstanceKHR) * maxInstances,
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        s.instanceAddr = s.instanceBuffer.deviceAddress(device.get());

        VkAccelerationStructureGeometryKHR geom = instancesGeometry(s.instanceAddr);

        VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
        buildInfo.sType         = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        buildInfo.type          = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        buildInfo.flags         = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
        buildInfo.mode          = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        buildInfo.geometryCount = 1;
        buildInfo.pGeometries   = &geom;

        VkAccelerationStructureBuildSizesInfoKHR sizes{};
        sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
        device.rt().getBuildSizes(device.get(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                                  &buildInfo, &maxInstances, &sizes);

        s.as = createAs(device, s.asBuffer, sizes.accelerationStructureSize,
                        VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR);
        s.scratchAddr = createScratch(device, s.scratchBuffer, sizes.buildScratchSize);
    }
}

void VulkanTlas::recordBuild(VkCommandBuffer cmd, uint32_t frameSlot,
                             const std::vector<VkAccelerationStructureInstanceKHR>& instances)
{
    Slot& s = slots_[frameSlot];

    const uint32_t count = static_cast<uint32_t>(instances.size());
    if (count > maxInstances_)
        throw std::runtime_error("VulkanTlas: instance count exceeds maxInstances");
    lastInstanceCount_ = count;

    // HOST_COHERENT + written before this command buffer is submitted, so
    // the host write is visible to the build without an explicit barrier.
    s.instanceBuffer.upload(device_->get(), instances.data(),
                            sizeof(VkAccelerationStructureInstanceKHR) * count);

    VkAccelerationStructureGeometryKHR geom = instancesGeometry(s.instanceAddr);

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
    buildInfo.sType                     = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    buildInfo.type                      = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    buildInfo.flags                     = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
    buildInfo.mode                      = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    buildInfo.dstAccelerationStructure  = s.as;
    buildInfo.geometryCount             = 1;
    buildInfo.pGeometries               = &geom;
    buildInfo.scratchData.deviceAddress = s.scratchAddr;

    VkAccelerationStructureBuildRangeInfoKHR range{};
    range.primitiveCount = count;
    const VkAccelerationStructureBuildRangeInfoKHR* pRange = &range;

    device_->rt().cmdBuild(cmd, 1, &buildInfo, &pRange);
}

void VulkanTlas::destroy(const VulkanDevice& device)
{
    for (Slot& s : slots_)
    {
        if (s.as == VK_NULL_HANDLE)
            continue;
        device.rt().destroyAccelerationStructure(device.get(), s.as, nullptr);
        s.as = VK_NULL_HANDLE;
        s.asBuffer.destroy(device.get());
        s.instanceBuffer.destroy(device.get());
        s.scratchBuffer.destroy(device.get());
    }
}
