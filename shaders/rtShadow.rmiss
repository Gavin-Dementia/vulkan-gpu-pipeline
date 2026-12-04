#version 460
#extension GL_EXT_ray_tracing : require

// Phase 25 - primary-ray miss (miss index 0): nothing hit, t = -1.

struct PrimaryPayload
{
    float t;
    vec3  n;
};

layout(location = 0) rayPayloadInEXT PrimaryPayload payload;

void main()
{
    payload.t = -1.0;
    payload.n = vec3(0.0);
}
