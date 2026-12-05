#version 460
#extension GL_EXT_ray_tracing : require

// Flat color per TLAS instance (instanceCustomIndex bits 0-15 = object
// index, bits 16-17 = BLAS LOD, see VulkanContext::buildRtInstances());
// the projectile (object index 343 == OBJECT_COUNT) is pure white so it's
// easy to spot; the ground plane (344, Phase 26) is flat mid-grey.

layout(location = 0) rayPayloadInEXT vec3 payload;

vec3 hashColor(uint i)
{
    uint h = i * 747796405u + 2891336453u;
    h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
    h = (h >> 22u) ^ h;
    return vec3(h & 0xFFu, (h >> 8u) & 0xFFu, (h >> 16u) & 0xFFu) / 255.0 * 0.8 + 0.2;
}

void main()
{
    uint objectIndex = uint(gl_InstanceCustomIndexEXT) & 0xFFFFu;
    payload = (objectIndex == 343u) ? vec3(1.0)
            : (objectIndex == 344u) ? vec3(0.5)
            : hashColor(objectIndex);
}
