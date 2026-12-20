#include "vulkan/raytracing/GiDenoiser.h"

#include "vulkan/device/VulkanDevice.h"

#include <array>
#include <stdexcept>
#include <vector>

namespace
{
// A set layout of `count` storage images (bindings 0..count-1), compute only.
// Every denoise pass reads and writes plain storage images; reprojection
// does its own bilinear weighting, so no samplers are needed.
VkDescriptorSetLayout makeStorageLayout(VkDevice device, uint32_t count)
{
    std::vector<VkDescriptorSetLayoutBinding> bindings(count);
    for (uint32_t i = 0; i < count; i++)
    {
        bindings[i].binding         = i;
        bindings[i].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo info{};
    info.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    info.bindingCount = count;
    info.pBindings    = bindings.data();

    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    if (vkCreateDescriptorSetLayout(device, &info, nullptr, &layout) != VK_SUCCESS)
        throw std::runtime_error("GiDenoiser: failed to create set layout");
    return layout;
}

VkDescriptorSet allocSet(VkDevice device, VkDescriptorPool pool, VkDescriptorSetLayout layout)
{
    VkDescriptorSetAllocateInfo info{};
    info.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    info.descriptorPool     = pool;
    info.descriptorSetCount = 1;
    info.pSetLayouts        = &layout;

    VkDescriptorSet set = VK_NULL_HANDLE;
    if (vkAllocateDescriptorSets(device, &info, &set) != VK_SUCCESS)
        throw std::runtime_error("GiDenoiser: failed to allocate descriptor set");
    return set;
}

// Binds views[i] to binding i (storage image, GENERAL layout).
void writeImages(VkDevice device, VkDescriptorSet set, std::initializer_list<VkImageView> views)
{
    std::vector<VkDescriptorImageInfo> infos;
    infos.reserve(views.size());
    for (VkImageView v : views)
        infos.push_back({ VK_NULL_HANDLE, v, VK_IMAGE_LAYOUT_GENERAL });

    std::vector<VkWriteDescriptorSet> writes(infos.size());
    for (uint32_t i = 0; i < writes.size(); i++)
    {
        writes[i].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet          = set;
        writes[i].dstBinding      = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        writes[i].pImageInfo      = &infos[i];
    }
    vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
}

void dispatch(VkCommandBuffer cmd, const VulkanComputePipeline& pipe, VkDescriptorSet set,
              const void* push, uint32_t pushSize, VkExtent2D extent)
{
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.get());
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe.layout(), 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, pipe.layout(), VK_SHADER_STAGE_COMPUTE_BIT, 0, pushSize, push);
    vkCmdDispatch(cmd, (extent.width + 7) / 8, (extent.height + 7) / 8, 1);
}

constexpr uint32_t kMaxSets      = 16;
constexpr uint32_t kMaxImageDesc = 128;
}

void GiDenoiser::create(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                        uint32_t width, uint32_t height, const VulkanRtImage& giOut)
{
    VkDevice dev = device.get();

    resolveLayout_ = makeStorageLayout(dev, 2);
    resolvePipe_.create(dev, resolveLayout_, "shaders/compiled/giResolve.comp.spv", sizeof(uint32_t) * 4);

    createImages(device, pool, queue, width, height);
    createSets(dev, giOut);
}

void GiDenoiser::recreate(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                          uint32_t width, uint32_t height, const VulkanRtImage& giOut)
{
    VkDevice dev = device.get();
    destroyImages(dev);
    createImages(device, pool, queue, width, height);
    createSets(dev, giOut);
    requestReset();
}

void GiDenoiser::destroy(VkDevice device)
{
    destroyImages(device);
    resolvePipe_.destroy(device);
    vkDestroyDescriptorSetLayout(device, resolveLayout_, nullptr);
    resolveLayout_ = VK_NULL_HANDLE;
}

void GiDenoiser::createImages(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                              uint32_t width, uint32_t height)
{
    extent_ = { width, height };
    raw_.create(device, pool, queue, width, height);
}

void GiDenoiser::destroyImages(VkDevice device)
{
    // The sets die with the pool.
    if (pool_ != VK_NULL_HANDLE)
        vkDestroyDescriptorPool(device, pool_, nullptr);
    pool_ = VK_NULL_HANDLE;
    resolveSet_ = VK_NULL_HANDLE;

    raw_.destroy(device);
}

void GiDenoiser::createSets(VkDevice device, const VulkanRtImage& giOut)
{
    VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kMaxImageDesc };
    VkDescriptorPoolCreateInfo info{};
    info.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    info.maxSets       = kMaxSets;
    info.poolSizeCount = 1;
    info.pPoolSizes    = &size;
    if (vkCreateDescriptorPool(device, &info, nullptr, &pool_) != VK_SUCCESS)
        throw std::runtime_error("GiDenoiser: failed to create descriptor pool");

    resolveSet_ = allocSet(device, pool_, resolveLayout_);
    writeImages(device, resolveSet_, { raw_.view(), giOut.view() });
}

void GiDenoiser::record(VkCommandBuffer cmd, uint64_t /*frameCounter*/, const GiDenoiseSettings& settings)
{
    // rtGI.rgen's storage writes to raw -> compute reads.
    VkMemoryBarrier rtToCompute{};
    rtToCompute.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    rtToCompute.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    rtToCompute.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd,
        VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        0, 1, &rtToCompute, 0, nullptr, 0, nullptr);

    const std::array<uint32_t, 4> resolvePush = {
        static_cast<uint32_t>(settings.view), settings.enabled ? 1u : 0u, 0u, 0u };
    dispatch(cmd, resolvePipe_, resolveSet_, resolvePush.data(), sizeof(resolvePush), extent_);

    resetPending_ = false;
}
