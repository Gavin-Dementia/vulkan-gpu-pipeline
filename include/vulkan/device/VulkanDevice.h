#pragma once

#include <vulkan/vulkan.h>
#include <vector>
#include <optional>

#include "vulkan/raytracing/RayTracingFunctions.h"

struct QueueFamilyIndices
{
    std::optional<uint32_t> graphicsFamily;
    std::optional<uint32_t> presentFamily;

    bool isComplete() const
    {
        return graphicsFamily.has_value() &&
               presentFamily.has_value();
    }
};

class VulkanDevice
{
public:
    static const std::vector<const char*> deviceExtensions;

    void create(VkInstance instance, VkSurfaceKHR surface);
    void destroy();

    VkDevice get() const {  return device;  }

    VkPhysicalDevice getPhysical() const {  return physicalDevice;  }

    VkQueue getGraphicsQueue() const {  return graphicsQueue;  }

    VkQueue getPresentQueue() const {  return presentQueue;  }

    VkSurfaceKHR getSurface() const {  return surface;  }

    uint32_t getGraphicsQueueFamily() const
    {  return graphicsQueueFamilyIndex; }

    // Nanoseconds per timestamp tick (VkPhysicalDeviceLimits::timestampPeriod)
    // and whether the graphics queue supports vkCmdWriteTimestamp at all -
    // both queried once in create(), not assumed, since not every GPU
    // supports timestamp queries on every queue family.
    float timestampPeriodNs() const     { return timestampPeriodNs_; }
    bool  supportsTimestampQueries() const { return supportsTimestampQueries_; }

    // Phase 24 - hardware ray tracing. True only when the chosen GPU
    // supports VK_KHR_acceleration_structure + VK_KHR_ray_tracing_pipeline
    // (+ deferred_host_operations, bufferDeviceAddress) and the
    // RENDERER_DISABLE_RT=1 override isn't set. Every RT object in the
    // codebase is gated on this - the raster path never depends on it.
    bool rayTracingSupported() const { return rayTracingSupported_; }

    // Valid only when rayTracingSupported().
    const VkPhysicalDeviceRayTracingPipelinePropertiesKHR& rtPipelineProperties() const
    { return rtPipelineProps_; }
    const VkPhysicalDeviceAccelerationStructurePropertiesKHR& asProperties() const
    { return asProps_; }
    const RayTracingFunctions& rt() const { return rtFns_; }

    const char* deviceName() const { return deviceName_; }

    // True when RENDERER_DISABLE_RT=1 turned RT off (vs. the GPU lacking it).
    bool rayTracingForceDisabled() const { return rtForceDisabled_; }

private:
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;

    VkQueue graphicsQueue = VK_NULL_HANDLE;
    VkQueue presentQueue = VK_NULL_HANDLE;

    VkSurfaceKHR surface = VK_NULL_HANDLE;

    uint32_t graphicsQueueFamilyIndex = 0;

    float timestampPeriodNs_ = 0.0f;
    bool  supportsTimestampQueries_ = false;

    bool rayTracingSupported_ = false;
    bool rtForceDisabled_ = false;
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR   rtPipelineProps_{};
    VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps_{};
    RayTracingFunctions rtFns_{};
    char deviceName_[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE] = {};

private:
    QueueFamilyIndices findQueueFamilies(VkPhysicalDevice device);

    bool isDeviceSuitable(VkPhysicalDevice device);

    bool checkDeviceExtensionSupport(VkPhysicalDevice device);

    // RT extensions present AND the required features reported supported.
    bool checkRayTracingSupport(VkPhysicalDevice device);

    void pickPhysicalDevice(VkInstance instance);

    void createLogicalDevice();

    void queryTimestampSupport();

    void queryRayTracingProperties();
};