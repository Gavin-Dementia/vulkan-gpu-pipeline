#include "vulkan/device/VulkanDevice.h"

#include <vector>
#include <set>
#include <stdexcept>
#include <cstring>
#include <iostream>
#include <cstdlib>

const std::vector<const char*> VulkanDevice::deviceExtensions = {
    VK_KHR_SWAPCHAIN_EXTENSION_NAME
};

namespace
{
// Phase 24 - only enabled when the chosen GPU supports all of them; see
// VulkanDevice::checkRayTracingSupport().
const std::vector<const char*> kRayTracingExtensions = {
    VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
    VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
    VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME
};

// RENDERER_DISABLE_RT=1 forces the non-RT path even on an RT-capable GPU,
// so the fallback can be verified on a machine that has RT hardware.
bool envDisablesRayTracing()
{
    const char* v = std::getenv("RENDERER_DISABLE_RT");
    return v && std::strcmp(v, "1") == 0;
}
}

void VulkanDevice::create(VkInstance instance, VkSurfaceKHR surface)
{
    this->surface = surface;

    pickPhysicalDevice(instance);
    createLogicalDevice();
    queryTimestampSupport();
    queryRayTracingProperties();
}

void VulkanDevice::destroy()
{
    if (device)
    {
        vkDestroyDevice(device, nullptr);
        device = VK_NULL_HANDLE;
    }
}

void VulkanDevice::pickPhysicalDevice(VkInstance instance)
{
    uint32_t deviceCount = 0;
    vkEnumeratePhysicalDevices(instance, &deviceCount, nullptr);

    if (deviceCount == 0)
        throw std::runtime_error("No GPU found");

    std::vector<VkPhysicalDevice> devices(deviceCount);
    vkEnumeratePhysicalDevices(instance, &deviceCount, devices.data());

    // Score instead of taking the first suitable device: on a laptop/desktop
    // with both an iGPU and a discrete GPU, enumeration order isn't a
    // preference order, and only the discrete one may support RT.
    const bool rtDisabled = envDisablesRayTracing();
    rtForceDisabled_ = rtDisabled;
    int bestScore = -1;

    for (auto& dev : devices)
    {
        if (!isDeviceSuitable(dev))
            continue;

        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(dev, &props);

        const bool rt = !rtDisabled && checkRayTracingSupport(dev);

        int score = 0;
        if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score += 1000;
        if (rt)                                                       score += 500;

        if (score > bestScore)
        {
            bestScore = score;
            physicalDevice = dev;
            rayTracingSupported_ = rt;
            std::strncpy(deviceName_, props.deviceName, sizeof(deviceName_) - 1);
        }
    }

    if (physicalDevice == VK_NULL_HANDLE)
        throw std::runtime_error("No suitable GPU found");

    std::cout << "[VulkanDevice] Using " << deviceName_
              << " (ray tracing: " << (rayTracingSupported_ ? "on" : (rtDisabled ? "off, RENDERER_DISABLE_RT=1" : "off")) << ")\n";
}

bool VulkanDevice::isDeviceSuitable(VkPhysicalDevice dev)
{
    QueueFamilyIndices indices = findQueueFamilies(dev);

    bool extensionsSupported = checkDeviceExtensionSupport(dev);

    return indices.isComplete() && extensionsSupported;
}

bool VulkanDevice::checkRayTracingSupport(VkPhysicalDevice dev)
{
    uint32_t count = 0;
    vkEnumerateDeviceExtensionProperties(dev, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> available(count);
    vkEnumerateDeviceExtensionProperties(dev, nullptr, &count, available.data());

    for (const char* required : kRayTracingExtensions)
    {
        bool found = false;
        for (const auto& ext : available)
            if (strcmp(ext.extensionName, required) == 0) { found = true; break; }
        if (!found) return false;
    }

    VkPhysicalDeviceRayTracingPipelineFeaturesKHR rtFeatures{};
    rtFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;

    VkPhysicalDeviceAccelerationStructureFeaturesKHR asFeatures{};
    asFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    asFeatures.pNext = &rtFeatures;

    VkPhysicalDeviceVulkan12Features v12{};
    v12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    v12.pNext = &asFeatures;

    VkPhysicalDeviceFeatures2 features2{};
    features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features2.pNext = &v12;

    vkGetPhysicalDeviceFeatures2(dev, &features2);

    return v12.bufferDeviceAddress &&
           asFeatures.accelerationStructure &&
           rtFeatures.rayTracingPipeline;
}

QueueFamilyIndices VulkanDevice::findQueueFamilies(VkPhysicalDevice dev)
{
    QueueFamilyIndices indices;

    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(dev, &count, nullptr);

    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(dev, &count, families.data());

    int i = 0;
    for (const auto& f : families)
    {
        if (f.queueFlags & VK_QUEUE_GRAPHICS_BIT)
            indices.graphicsFamily = i;

        VkBool32 presentSupport = false;
        vkGetPhysicalDeviceSurfaceSupportKHR(dev, i, surface, &presentSupport);

        if (presentSupport)
            indices.presentFamily = i;

        if (indices.isComplete())
            break;

        i++;
    }

    return indices;
}

bool VulkanDevice::checkDeviceExtensionSupport(VkPhysicalDevice device)
{
    uint32_t count;
    vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr);

    std::vector<VkExtensionProperties> available(count);
    vkEnumerateDeviceExtensionProperties(device, nullptr, &count, available.data());

    for (const char* required : deviceExtensions)
    {
        bool found = false;

        for (const auto& ext : available)
        {
            if (strcmp(ext.extensionName, required) == 0)
            {
                found = true;
                break;
            }
        }

        if (!found) return false;
    }

    return true;
}

void VulkanDevice::createLogicalDevice()
{
    QueueFamilyIndices indices = findQueueFamilies(physicalDevice);

    graphicsQueueFamilyIndex = indices.graphicsFamily.value();

    std::vector<VkDeviceQueueCreateInfo> queueCreateInfos;

    std::set<uint32_t> uniqueFamilies =
    {
        indices.graphicsFamily.value(),
        indices.presentFamily.value()
    };

    float priority = 1.0f;

    for (uint32_t family : uniqueFamilies)
    {
        VkDeviceQueueCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        info.queueFamilyIndex = family;
        info.queueCount = 1;
        info.pQueuePriorities = &priority;

        queueCreateInfos.push_back(info);
    }

    VkPhysicalDeviceFeatures features{};

    // Phase 24 - RT extensions + features only when the chosen GPU supports
    // them. Without RT, the extension list and feature set are exactly what
    // they were before (swapchain only, all-false features).
    std::vector<const char*> extensions = deviceExtensions;

    VkPhysicalDeviceRayTracingPipelineFeaturesKHR rtFeatures{};
    rtFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;
    rtFeatures.rayTracingPipeline = VK_TRUE;

    VkPhysicalDeviceAccelerationStructureFeaturesKHR asFeatures{};
    asFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    asFeatures.accelerationStructure = VK_TRUE;
    asFeatures.pNext = &rtFeatures;

    VkPhysicalDeviceVulkan12Features v12{};
    v12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    v12.bufferDeviceAddress = VK_TRUE;
    v12.pNext = &asFeatures;

    VkPhysicalDeviceFeatures2 features2{};
    features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features2.features = features;
    features2.pNext = &v12;

    if (rayTracingSupported_)
        extensions.insert(extensions.end(), kRayTracingExtensions.begin(), kRayTracingExtensions.end());

    VkDeviceCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;

    createInfo.queueCreateInfoCount =
        static_cast<uint32_t>(queueCreateInfos.size());

    createInfo.pQueueCreateInfos = queueCreateInfos.data();

    // pEnabledFeatures and a VkPhysicalDeviceFeatures2 in pNext are
    // mutually exclusive.
    if (rayTracingSupported_)
        createInfo.pNext = &features2;
    else
        createInfo.pEnabledFeatures = &features;

    createInfo.enabledExtensionCount =
        static_cast<uint32_t>(extensions.size());

    createInfo.ppEnabledExtensionNames = extensions.data();

    if (vkCreateDevice(physicalDevice, &createInfo, nullptr, &device) != VK_SUCCESS)
        throw std::runtime_error("Failed to create logical device");

    vkGetDeviceQueue(device, indices.graphicsFamily.value(), 0, &graphicsQueue);
    vkGetDeviceQueue(device, indices.presentFamily.value(), 0, &presentQueue);
}

void VulkanDevice::queryTimestampSupport()
{
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physicalDevice, &props);
    timestampPeriodNs_ = props.limits.timestampPeriod;

    // timestampComputeAndGraphics covers every queue, including the
    // graphics queue used here - if false, fall back to checking the
    // specific queue family's own timestampValidBits rather than
    // assuming support (not every GPU/queue combination has it).
    bool supported = props.limits.timestampComputeAndGraphics == VK_TRUE;

    if (!supported)
    {
        uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &count, families.data());

        if (graphicsQueueFamilyIndex < families.size())
            supported = families[graphicsQueueFamilyIndex].timestampValidBits != 0;
    }

    supportsTimestampQueries_ = supported && timestampPeriodNs_ > 0.0f;

    if (!supportsTimestampQueries_)
        std::cout << "[VulkanDevice] GPU does not support timestamp queries; GPU timing disabled\n";
}


void VulkanDevice::queryRayTracingProperties()
{
    if (!rayTracingSupported_)
        return;

    rtPipelineProps_.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR;
    asProps_.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
    asProps_.pNext = &rtPipelineProps_;

    VkPhysicalDeviceProperties2 props2{};
    props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props2.pNext = &asProps_;
    vkGetPhysicalDeviceProperties2(physicalDevice, &props2);

    // Don't keep a dangling pNext chain in the stored copies.
    asProps_.pNext = nullptr;
    rtPipelineProps_.pNext = nullptr;

    rtFns_.load(device);
}
