#version 460
#extension GL_EXT_ray_tracing : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_buffer_reference_uvec2 : require

// Phase 25 - primary-ray closest hit: returns the hit distance and the
// world-space geometric (face) normal. Vertices are fetched through the
// geometry table (RT set binding 2): entry = BLAS LOD from
// instanceCustomIndex bits 16-17 (see VulkanContext::buildRtInstances()).
// Addresses are read as uvec2 so no shaderInt64 is needed.

struct GeometryEntry
{
    uvec2 vertexAddr;
    uvec2 indexAddr;
};

layout(set = 0, binding = 2, std430) readonly buffer GeometryTable
{
    GeometryEntry entries[];
} geometry;

// Vertex = vec3 position, vec3 normal, vec2 uv = 8 floats (32 bytes),
// read as a flat float array to sidestep vec3 alignment rules.
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer Floats { float f[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer Uints  { uint  u[]; };

struct PrimaryPayload
{
    float t;
    vec3  n;
};

layout(location = 0) rayPayloadInEXT PrimaryPayload payload;

vec3 fetchPosition(Floats vtx, uint vertexIndex)
{
    uint o = vertexIndex * 8u;
    return vec3(vtx.f[o], vtx.f[o + 1u], vtx.f[o + 2u]);
}

void main()
{
    uint lod = (uint(gl_InstanceCustomIndexEXT) >> 16) & 3u;
    GeometryEntry e = geometry.entries[lod];

    Floats vtx = Floats(e.vertexAddr);
    Uints  idx = Uints(e.indexAddr);

    uint base = uint(gl_PrimitiveID) * 3u;
    vec3 p0 = fetchPosition(vtx, idx.u[base]);
    vec3 p1 = fetchPosition(vtx, idx.u[base + 1u]);
    vec3 p2 = fetchPosition(vtx, idx.u[base + 2u]);

    vec3 nObj = cross(p1 - p0, p2 - p0);

    // Normal transform = inverse-transpose of object->world's 3x3, i.e.
    // transpose(worldToObject 3x3): n * M == transpose(M) * n.
    vec3 nWorld = normalize(nObj * mat3(gl_WorldToObjectEXT));

    payload.t = gl_HitTEXT;
    payload.n = nWorld;
}
