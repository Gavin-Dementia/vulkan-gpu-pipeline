#include "vulkan/raytracing/VulkanRayTracingPipeline.h"

#include "vulkan/device/VulkanDevice.h"
#include "vulkan/resource/ShaderLoader.h"

#include <array>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace
{
uint32_t alignUp(uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); }
VkDeviceAddress alignUp64(VkDeviceAddress v, VkDeviceAddress a) { return (v + a - 1) & ~(a - 1); }
}

void VulkanRayTracingPipeline::create(const VulkanDevice& device, VkDescriptorSetLayout setLayout,
                                      const char* rgenPath, const std::vector<const char*>& missPaths,
                                      const char* rchitPath, uint32_t pushConstantSize)
{
    if (missPaths.empty())
        throw std::runtime_error("VulkanRayTracingPipeline: at least one miss shader required");

    device_ = &device;
    VkDevice dev = device.get();

    // ---- layout
    VkPushConstantRange push{};
    push.stageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR;
    push.offset     = 0;
    push.size       = pushConstantSize;

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount         = 1;
    layoutInfo.pSetLayouts            = &setLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges    = &push;
    if (vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &layout_) != VK_SUCCESS)
        throw std::runtime_error("VulkanRayTracingPipeline: failed to create layout");

    // ---- stages (and groups, 1:1): 0 = raygen, 1..N = miss, N+1 = closest-hit
    const uint32_t missCount = static_cast<uint32_t>(missPaths.size());
    const uint32_t hitIndex  = 1 + missCount;

    std::vector<VkShaderModule> modules;
    modules.push_back(ShaderLoader::load(dev, rgenPath));
    for (const char* p : missPaths)
        modules.push_back(ShaderLoader::load(dev, p));
    modules.push_back(ShaderLoader::load(dev, rchitPath));

    std::vector<VkPipelineShaderStageCreateInfo> stages(modules.size());
    for (uint32_t i = 0; i < modules.size(); i++)
    {
        stages[i].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage  = (i == 0)        ? VK_SHADER_STAGE_RAYGEN_BIT_KHR
                         : (i == hitIndex) ? VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR
                                           : VK_SHADER_STAGE_MISS_BIT_KHR;
        stages[i].module = modules[i];
        stages[i].pName  = "main";
    }

    // ---- groups: raygen (general), miss x N (general), hit (triangles)
    std::vector<VkRayTracingShaderGroupCreateInfoKHR> groups(modules.size());
    for (uint32_t i = 0; i < groups.size(); i++)
    {
        auto& g = groups[i];
        g.sType              = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR;
        g.generalShader      = VK_SHADER_UNUSED_KHR;
        g.closestHitShader   = VK_SHADER_UNUSED_KHR;
        g.anyHitShader       = VK_SHADER_UNUSED_KHR;
        g.intersectionShader = VK_SHADER_UNUSED_KHR;
        if (i == hitIndex)
        {
            g.type             = VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR;
            g.closestHitShader = i;
        }
        else
        {
            g.type          = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
            g.generalShader = i;
        }
    }

    VkRayTracingPipelineCreateInfoKHR info{};
    info.sType                        = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR;
    info.stageCount                   = static_cast<uint32_t>(stages.size());
    info.pStages                      = stages.data();
    info.groupCount                   = static_cast<uint32_t>(groups.size());
    info.pGroups                      = groups.data();
    info.maxPipelineRayRecursionDepth = 1;   // raygen -> one traceRayEXT, no recursion from hit shaders
    info.layout                       = layout_;

    VkResult res = device.rt().createPipelines(dev, VK_NULL_HANDLE, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline_);

    for (VkShaderModule m : modules)
        vkDestroyShaderModule(dev, m, nullptr);

    if (res != VK_SUCCESS)
        throw std::runtime_error("VulkanRayTracingPipeline: failed to create pipeline");

    // ---- shader binding table
    const auto& props = device.rtPipelineProperties();
    const uint32_t handleSize    = props.shaderGroupHandleSize;
    const uint32_t handleStride  = alignUp(handleSize, props.shaderGroupHandleAlignment);
    const uint32_t baseAlign     = props.shaderGroupBaseAlignment;
    const uint32_t groupCount    = static_cast<uint32_t>(groups.size());

    std::vector<uint8_t> handles(static_cast<size_t>(handleSize) * groupCount);
    if (device.rt().getGroupHandles(dev, pipeline_, 0, groupCount, handles.size(), handles.data()) != VK_SUCCESS)
        throw std::runtime_error("VulkanRayTracingPipeline: failed to get group handles");

    // Every record is padded to regionSize, so record g sits at
    // regionSize * g: raygen at 0, miss i at 1 + i, hit at 1 + N. Raygen's
    // size must equal its stride; the miss region is N records at stride
    // regionSize (a multiple of shaderGroupHandleAlignment, so legal).
    const uint32_t regionSize = alignUp(handleStride, baseAlign);
    const VkDeviceSize sbtSize = static_cast<VkDeviceSize>(regionSize) * groupCount + baseAlign;  // + slack to align the base

    sbtBuffer_.create(device.getPhysical(), dev, sbtSize,
                      VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);

    const VkDeviceAddress rawAddr  = sbtBuffer_.deviceAddress(dev);
    const VkDeviceAddress baseAddr = alignUp64(rawAddr, baseAlign);
    const VkDeviceSize    baseOff  = baseAddr - rawAddr;

    std::vector<uint8_t> sbt(static_cast<size_t>(sbtSize), 0);
    for (uint32_t g = 0; g < groupCount; g++)
        std::memcpy(sbt.data() + baseOff + static_cast<size_t>(regionSize) * g,
                    handles.data() + static_cast<size_t>(handleSize) * g, handleSize);
    sbtBuffer_.upload(dev, sbt.data(), sbtSize);

    raygenRegion_ = { baseAddr,                                       regionSize,   regionSize };
    missRegion_   = { baseAddr + regionSize,                          regionSize,
                      static_cast<VkDeviceSize>(regionSize) * missCount };
    hitRegion_    = { baseAddr + static_cast<VkDeviceAddress>(regionSize) * hitIndex, handleStride, regionSize };
    callableRegion_ = {};
}

void VulkanRayTracingPipeline::traceRays(VkCommandBuffer cmd, uint32_t width, uint32_t height) const
{
    device_->rt().cmdTraceRays(cmd, &raygenRegion_, &missRegion_, &hitRegion_, &callableRegion_,
                               width, height, 1);
}

void VulkanRayTracingPipeline::destroy(const VulkanDevice& device)
{
    if (pipeline_ == VK_NULL_HANDLE)
        return;
    sbtBuffer_.destroy(device.get());
    vkDestroyPipeline(device.get(), pipeline_, nullptr);
    vkDestroyPipelineLayout(device.get(), layout_, nullptr);
    pipeline_ = VK_NULL_HANDLE;
    layout_ = VK_NULL_HANDLE;
}
