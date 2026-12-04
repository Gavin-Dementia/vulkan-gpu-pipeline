#pragma once

#include <vulkan/vulkan.h>

// KHR ray tracing / acceleration structure entry points. These are
// extension functions, so the Vulkan loader's static exports don't
// cover them - they have to be fetched with vkGetDeviceProcAddr after
// the logical device is created. Only loaded when
// VulkanDevice::rayTracingSupported() is true; every pointer stays
// nullptr otherwise.
struct RayTracingFunctions
{
    PFN_vkCreateAccelerationStructureKHR         createAccelerationStructure  = nullptr;
    PFN_vkDestroyAccelerationStructureKHR        destroyAccelerationStructure = nullptr;
    PFN_vkGetAccelerationStructureBuildSizesKHR  getBuildSizes                = nullptr;
    PFN_vkCmdBuildAccelerationStructuresKHR      cmdBuild                     = nullptr;
    PFN_vkGetAccelerationStructureDeviceAddressKHR getAddress                 = nullptr;
    PFN_vkCreateRayTracingPipelinesKHR           createPipelines              = nullptr;
    PFN_vkGetRayTracingShaderGroupHandlesKHR     getGroupHandles              = nullptr;
    PFN_vkCmdTraceRaysKHR                        cmdTraceRays                 = nullptr;

    // Throws if any entry point is missing.
    void load(VkDevice device);
};
