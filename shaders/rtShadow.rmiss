#version 460
#extension GL_EXT_ray_tracing : require

// Phase 25 - primary-ray miss (miss index 0): nothing hit, t = -1.

struct PrimaryPayload   // must match rtShadow.rgen / rtShadow.rchit
{
    float t;
    vec3  n;
    vec3  origin;
};

layout(location = 0) rayPayloadInEXT PrimaryPayload payload;

void main()
{
    payload.t = -1.0;
    payload.n = vec3(0.0);
    payload.origin = vec3(0.0);
}
