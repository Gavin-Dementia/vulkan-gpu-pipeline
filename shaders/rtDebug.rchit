#version 460
#extension GL_EXT_ray_tracing : require

// Flat color per TLAS instance (instanceCustomIndex = grid index, see
// VulkanContext::buildRtInstances()); the projectile (index 343 ==
// OBJECT_COUNT) is pure white so it's easy to spot.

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
    payload = (gl_InstanceCustomIndexEXT == 343) ? vec3(1.0) : hashColor(uint(gl_InstanceCustomIndexEXT));
}
