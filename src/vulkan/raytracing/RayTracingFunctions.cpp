#include "vulkan/raytracing/RayTracingFunctions.h"

#include <stdexcept>
#include <string>

namespace
{
template <typename T>
void loadFn(VkDevice device, T& out, const char* name)
{
    out = reinterpret_cast<T>(vkGetDeviceProcAddr(device, name));
    if (!out)
        throw std::runtime_error(std::string("Failed to load ") + name);
}
}

void RayTracingFunctions::load(VkDevice device)
{
    loadFn(device, createAccelerationStructure,  "vkCreateAccelerationStructureKHR");
    loadFn(device, destroyAccelerationStructure, "vkDestroyAccelerationStructureKHR");
    loadFn(device, getBuildSizes,                "vkGetAccelerationStructureBuildSizesKHR");
    loadFn(device, cmdBuild,                     "vkCmdBuildAccelerationStructuresKHR");
    loadFn(device, getAddress,                   "vkGetAccelerationStructureDeviceAddressKHR");
    loadFn(device, createPipelines,              "vkCreateRayTracingPipelinesKHR");
    loadFn(device, getGroupHandles,              "vkGetRayTracingShaderGroupHandlesKHR");
    loadFn(device, cmdTraceRays,                 "vkCmdTraceRaysKHR");
}
