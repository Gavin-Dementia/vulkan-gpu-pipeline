#include "vulkan/raytracing/RayTracingDescriptor.h"

#include <stdexcept>

namespace
{
VkDescriptorSetLayoutBinding makeBinding(uint32_t binding, VkDescriptorType type, VkShaderStageFlags stages)
{
    VkDescriptorSetLayoutBinding b{};
    b.binding         = binding;
    b.descriptorType  = type;
    b.descriptorCount = 1;
    b.stageFlags      = stages;
    return b;
}
}

void RayTracingDescriptor::create(VkDevice device)
{
    const std::array<VkDescriptorSetLayoutBinding, 9> bindings = {
        makeBinding(0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, VK_SHADER_STAGE_RAYGEN_BIT_KHR),
        makeBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,              VK_SHADER_STAGE_RAYGEN_BIT_KHR),
        makeBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR),
        makeBinding(3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,              VK_SHADER_STAGE_RAYGEN_BIT_KHR),
        makeBinding(4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,     VK_SHADER_STAGE_RAYGEN_BIT_KHR),
        makeBinding(5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,     VK_SHADER_STAGE_RAYGEN_BIT_KHR),
        makeBinding(6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             VK_SHADER_STAGE_RAYGEN_BIT_KHR),
        makeBinding(7, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,              VK_SHADER_STAGE_RAYGEN_BIT_KHR),
        makeBinding(8, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,              VK_SHADER_STAGE_RAYGEN_BIT_KHR),
    };

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = static_cast<uint32_t>(bindings.size());
    layoutInfo.pBindings    = bindings.data();
    if (vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &layout_) != VK_SUCCESS)
        throw std::runtime_error("RayTracingDescriptor: failed to create layout");

    std::array<VkDescriptorPoolSize, 4> sizes{};
    sizes[0] = { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, kSlots };
    sizes[1] = { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4 * kSlots };
    sizes[2] = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * kSlots };
    sizes[3] = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * kSlots };

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets       = kSlots;
    poolInfo.poolSizeCount = static_cast<uint32_t>(sizes.size());
    poolInfo.pPoolSizes    = sizes.data();
    if (vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool_) != VK_SUCCESS)
        throw std::runtime_error("RayTracingDescriptor: failed to create pool");

    std::array<VkDescriptorSetLayout, kSlots> layouts;
    layouts.fill(layout_);

    VkDescriptorSetAllocateInfo alloc{};
    alloc.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    alloc.descriptorPool     = pool_;
    alloc.descriptorSetCount = kSlots;
    alloc.pSetLayouts        = layouts.data();
    if (vkAllocateDescriptorSets(device, &alloc, sets_.data()) != VK_SUCCESS)
        throw std::runtime_error("RayTracingDescriptor: failed to allocate sets");
}

void RayTracingDescriptor::update(VkDevice device, uint32_t slot, const RtDescriptorResources& res)
{
    VkWriteDescriptorSetAccelerationStructureKHR asInfo{};
    asInfo.sType                      = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
    asInfo.accelerationStructureCount = 1;
    asInfo.pAccelerationStructures    = &res.tlas;

    VkDescriptorImageInfo rtInfo{};
    rtInfo.imageView   = res.rtView;
    rtInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorBufferInfo geoInfo{};
    geoInfo.buffer = res.geometryTable;
    geoInfo.offset = 0;
    geoInfo.range  = res.geometrySize;

    VkDescriptorImageInfo giInfo{};
    giInfo.imageView   = res.giView;
    giInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorImageInfo envInfo{};
    envInfo.imageView   = res.envView;
    envInfo.sampler     = res.envSampler;
    envInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkDescriptorImageInfo irrInfo{};
    irrInfo.imageView   = res.irrView;
    irrInfo.sampler     = res.irrSampler;
    irrInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkDescriptorBufferInfo motionInfo{};
    motionInfo.buffer = res.motionBuffer;
    motionInfo.offset = 0;
    motionInfo.range  = sizeof(RtMotionData);

    VkDescriptorImageInfo surfaceInfo{};
    surfaceInfo.imageView   = res.surfaceView;
    surfaceInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorImageInfo motionImgInfo{};
    motionImgInfo.imageView   = res.motionView;
    motionImgInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    auto write = [&](uint32_t binding, VkDescriptorType type)
    {
        VkWriteDescriptorSet w{};
        w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet          = sets_[slot];
        w.dstBinding      = binding;
        w.descriptorCount = 1;
        w.descriptorType  = type;
        return w;
    };

    std::array<VkWriteDescriptorSet, 9> writes = {
        write(0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR),
        write(1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
        write(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
        write(3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
        write(4, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        write(5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
        write(6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
        write(7, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
        write(8, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
    };
    writes[0].pNext       = &asInfo;
    writes[1].pImageInfo  = &rtInfo;
    writes[2].pBufferInfo = &geoInfo;
    writes[3].pImageInfo  = &giInfo;
    writes[4].pImageInfo  = &envInfo;
    writes[5].pImageInfo  = &irrInfo;
    writes[6].pBufferInfo = &motionInfo;
    writes[7].pImageInfo  = &surfaceInfo;
    writes[8].pImageInfo  = &motionImgInfo;

    vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
}

void RayTracingDescriptor::destroy(VkDevice device)
{
    if (layout_ == VK_NULL_HANDLE)
        return;
    vkDestroyDescriptorPool(device, pool_, nullptr);
    vkDestroyDescriptorSetLayout(device, layout_, nullptr);
    pool_ = VK_NULL_HANDLE;
    layout_ = VK_NULL_HANDLE;
}
