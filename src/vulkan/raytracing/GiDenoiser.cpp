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

void imageBarrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
                  VkAccessFlags srcAccess, VkAccessFlags dstAccess,
                  VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage)
{
    VkImageMemoryBarrier b{};
    b.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image               = image;
    b.subresourceRange    = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    b.oldLayout           = from;
    b.newLayout           = to;
    b.srcAccessMask       = srcAccess;
    b.dstAccessMask       = dstAccess;
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

void computeToCompute(VkCommandBuffer cmd)
{
    VkMemoryBarrier m{};
    m.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    m.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    m.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 1, &m, 0, nullptr, 0, nullptr);
}

constexpr VkFormat kF32 = VK_FORMAT_R32G32B32A32_SFLOAT;
constexpr uint32_t kMaxSets      = 16;
constexpr uint32_t kMaxImageDesc = 128;
}

void GiDenoiser::create(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                        uint32_t width, uint32_t height, const VulkanRtImage& giOut)
{
    VkDevice dev = device.get();

    temporalLayout_ = makeStorageLayout(dev, 10);
    temporalPipe_.create(dev, temporalLayout_, "shaders/compiled/giTemporal.comp.spv", sizeof(uint32_t) * 4);
    atrousLayout_ = makeStorageLayout(dev, 4);
    atrousPipe_.create(dev, atrousLayout_, "shaders/compiled/giAtrous.comp.spv", sizeof(uint32_t) * 4);
    resolveLayout_ = makeStorageLayout(dev, 6);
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
    atrousPipe_.destroy(device);
    temporalPipe_.destroy(device);
    vkDestroyDescriptorSetLayout(device, resolveLayout_, nullptr);
    vkDestroyDescriptorSetLayout(device, atrousLayout_, nullptr);
    vkDestroyDescriptorSetLayout(device, temporalLayout_, nullptr);
    resolveLayout_  = VK_NULL_HANDLE;
    atrousLayout_   = VK_NULL_HANDLE;
    temporalLayout_ = VK_NULL_HANDLE;
}

void GiDenoiser::createImages(const VulkanDevice& device, VkCommandPool pool, VkQueue queue,
                              uint32_t width, uint32_t height)
{
    extent_ = { width, height };
    raw_.create(device, pool, queue, width, height);
    surface_.create(device, pool, queue, width, height, kF32);
    motion_.create(device, pool, queue, width, height, kF32);
    for (int i = 0; i < 2; i++)
    {
        surfaceHist_[i].create(device, pool, queue, width, height, kF32);
        history_[i].create(device, pool, queue, width, height);
        moments_[i].create(device, pool, queue, width, height);
        atrous_[i].create(device, pool, queue, width, height);
    }
    temporal_.create(device, pool, queue, width, height);
    debug_.create(device, pool, queue, width, height);
    layoutsReady_ = false;
}

void GiDenoiser::destroyImages(VkDevice device)
{
    // The sets die with the pool.
    if (pool_ != VK_NULL_HANDLE)
        vkDestroyDescriptorPool(device, pool_, nullptr);
    pool_ = VK_NULL_HANDLE;
    for (int i = 0; i < 2; i++)
    {
        temporalSet_[i] = VK_NULL_HANDLE;
        for (VkDescriptorSet& s : atrousSet_[i])  s = VK_NULL_HANDLE;
        for (VkDescriptorSet& s : resolveSet_[i]) s = VK_NULL_HANDLE;
    }

    raw_.destroy(device);
    surface_.destroy(device);
    motion_.destroy(device);
    for (int i = 0; i < 2; i++)
    {
        surfaceHist_[i].destroy(device);
        history_[i].destroy(device);
        moments_[i].destroy(device);
        atrous_[i].destroy(device);
    }
    temporal_.destroy(device);
    debug_.destroy(device);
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

    // Set p reads the (1 - p) history half and writes the p half.
    for (int p = 0; p < 2; p++)
    {
        const int q = 1 - p;
        temporalSet_[p] = allocSet(device, pool_, temporalLayout_);
        writeImages(device, temporalSet_[p], {
            raw_.view(), surface_.view(), motion_.view(),
            surfaceHist_[q].view(), history_[q].view(), moments_[q].view(),
            surfaceHist_[p].view(), history_[p].view(), moments_[p].view(),
            temporal_.view() });

        // A-trous: input, surface, output, history[p] (written by
        // iteration 0 only, bound in every set to keep one layout).
        const VkImageView atrousIn[3]  = { temporal_.view(),  atrous_[0].view(), atrous_[1].view() };
        const VkImageView atrousOut[3] = { atrous_[0].view(), atrous_[1].view(), atrous_[0].view() };
        for (int k = 0; k < 3; k++)
        {
            atrousSet_[p][k] = allocSet(device, pool_, atrousLayout_);
            writeImages(device, atrousSet_[p][k], {
                atrousIn[k], surface_.view(), atrousOut[k], history_[p].view() });
        }

        // Binding 1 (final) = the last a-trous output, atrous[f].
        for (int f = 0; f < 2; f++)
        {
            resolveSet_[p][f] = allocSet(device, pool_, resolveLayout_);
            writeImages(device, resolveSet_[p][f], {
                raw_.view(), atrous_[f].view(), temporal_.view(), history_[p].view(),
                giOut.view(), debug_.view() });
        }
    }
}

// Persistent images: SHADER_READ_ONLY (VulkanRtImage::create()) -> GENERAL,
// once per create/recreate. Contents are discarded, so history restarts.
void GiDenoiser::initLayouts(VkCommandBuffer cmd)
{
    VulkanRtImage* persistent[] = { &surfaceHist_[0], &surfaceHist_[1], &history_[0], &history_[1],
                                    &moments_[0], &moments_[1], &temporal_, &atrous_[0], &atrous_[1] };
    for (VulkanRtImage* img : persistent)
        imageBarrier(cmd, img->image(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                     0, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                     VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    layoutsReady_ = true;
    resetPending_ = true;
}

void GiDenoiser::record(VkCommandBuffer cmd, uint64_t frameCounter, const GiDenoiseSettings& settings)
{
    if (!layoutsReady_)
        initLayouts(cmd);

    // rtGI.rgen's writes (raw/surface/motion) and the previous frame's
    // denoise writes (history halves) -> this frame's compute reads/writes.
    VkMemoryBarrier toCompute{};
    toCompute.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    toCompute.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    toCompute.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd,
        VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        0, 1, &toCompute, 0, nullptr, 0, nullptr);

    // Debug image: fully rewritten when a debug view is on; otherwise
    // nothing shows it, so discarding its contents is fine.
    imageBarrier(cmd, debug_.image(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                 0, VK_ACCESS_SHADER_WRITE_BIT,
                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);

    const uint32_t p = static_cast<uint32_t>(frameCounter & 1u);

    // Iteration i writes atrous[i & 1]; Final reads the last one. The
    // a-trous chain runs in every view (not only Final) so the history
    // the next frame accumulates onto does not depend on the view.
    const int iterations = settings.iterations < 1 ? 1 : (settings.iterations > 5 ? 5 : settings.iterations);
    const uint32_t finalIdx = static_cast<uint32_t>((iterations - 1) & 1);

    if (settings.enabled)
    {
        const std::array<uint32_t, 4> temporalPush = { resetPending_ ? 1u : 0u, 0u, 0u, 0u };
        dispatch(cmd, temporalPipe_, temporalSet_[p], temporalPush.data(), sizeof(temporalPush), extent_);
        computeToCompute(cmd);
        resetPending_ = false;

        for (int i = 0; i < iterations; i++)
        {
            const int k = (i == 0) ? 0 : (i & 1 ? 1 : 2);
            const std::array<uint32_t, 4> atrousPush = { 1u << i, i == 0 ? 1u : 0u, 0u, 0u };
            dispatch(cmd, atrousPipe_, atrousSet_[p][k], atrousPush.data(), sizeof(atrousPush), extent_);
            computeToCompute(cmd);
        }
    }

    const std::array<uint32_t, 4> resolvePush = {
        static_cast<uint32_t>(settings.view), settings.enabled ? 1u : 0u, 0u, 0u };
    dispatch(cmd, resolvePipe_, resolveSet_[p][finalIdx], resolvePush.data(), sizeof(resolvePush), extent_);

    imageBarrier(cmd, debug_.image(), VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                 VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
}
