#version 460
#extension GL_EXT_ray_tracing : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_buffer_reference_uvec2 : require

// Phase 25 - primary-ray closest hit. Returns the hit distance, the
// world-space interpolated (smooth) normal, and the shadow-ray origin.
// Vertices are fetched through the geometry table (RT set binding 2):
// entry = BLAS LOD from instanceCustomIndex bits 16-17 (see
// VulkanContext::buildRtInstances()). Addresses are read as uvec2 so no
// shaderInt64 is needed.
//
// Smooth normal + shadow-terminator offset: with the face normal, the
// light-facing test followed triangle facets, so the lit/unlit boundary
// on curved surfaces was a staircase. The smooth normal matches what the
// raster NdotL term uses. But a shadow ray from a flat facet whose smooth
// normal faces the light can still clip the neighbouring facets. So the
// origin is moved onto the curved surface the vertex normals describe:
// P' = P - sum_i b_i * min(0, dot(P - X_i, n_i)) * n_i
// (Hanika, "Hacking the Shadow Terminator", Ray Tracing Gems II ch. 4).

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
    vec3  n;        // world-space smooth normal, facing the incoming ray's side
    vec3  origin;   // world-space shadow-ray origin (terminator-corrected + epsilon)
    uint  slot;     // Phase 26 - geometry-table entry = material slot
                    // (0 grid, 2 projectile, 3 ground plane); rtGI.rgen
                    // picks the bounce albedo by it
    vec3  objPos;   // Phase 27 - object-space hit point (before the
                    // terminator offset); rtGI.rgen reprojects it with the
                    // previous frame's instance transform
    uint  instanceId; // Phase 27 - instanceCustomIndex bits 0-15
};

layout(location = 0) rayPayloadInEXT PrimaryPayload payload;
hitAttributeEXT vec2 attribs;

vec3 fetchVec3(Floats vtx, uint vertexIndex, uint offset)
{
    uint o = vertexIndex * 8u + offset;
    return vec3(vtx.f[o], vtx.f[o + 1u], vtx.f[o + 2u]);
}

void main()
{
    uint lod = (uint(gl_InstanceCustomIndexEXT) >> 16) & 3u;
    GeometryEntry e = geometry.entries[lod];

    Floats vtx = Floats(e.vertexAddr);
    Uints  idx = Uints(e.indexAddr);

    uint base = uint(gl_PrimitiveID) * 3u;
    uint i0 = idx.u[base], i1 = idx.u[base + 1u], i2 = idx.u[base + 2u];

    vec3 p0 = fetchVec3(vtx, i0, 0u), p1 = fetchVec3(vtx, i1, 0u), p2 = fetchVec3(vtx, i2, 0u);
    vec3 n0 = normalize(fetchVec3(vtx, i0, 3u));
    vec3 n1 = normalize(fetchVec3(vtx, i1, 3u));
    vec3 n2 = normalize(fetchVec3(vtx, i2, 3u));

    vec3 b = vec3(1.0 - attribs.x - attribs.y, attribs.x, attribs.y);

    // Outward face normal: the cross product's sign depends on winding, so
    // orient it to agree with the (authoritative, outward) vertex normals
    // instead of relying on the API's front-face convention.
    mat3 normalToWorld = mat3(gl_WorldToObjectEXT);   // see note below
    vec3 faceObj = cross(p1 - p0, p2 - p0);
    if (dot(faceObj, n0 + n1 + n2) < 0.0)
        faceObj = -faceObj;
    vec3 nGeom = normalize(faceObj * normalToWorld);

    // Ray hit the inside / back of the surface: flip everything to the
    // ray's side, so the offsets below push toward the side it came from.
    if (dot(nGeom, gl_WorldRayDirectionEXT) > 0.0)
    {
        nGeom = -nGeom;
        n0 = -n0; n1 = -n1; n2 = -n2;
    }

    vec3 P = b.x * p0 + b.y * p1 + b.z * p2;   // object space

    // Terminator offset (object space; uniform scale, so normals stay valid).
    vec3 Pp = P
        - b.x * min(0.0, dot(P - p0, n0)) * n0
        - b.y * min(0.0, dot(P - p1, n1)) * n1
        - b.z * min(0.0, dot(P - p2, n2)) * n2;

    // Note: normal transform = inverse-transpose of object->world's 3x3,
    // i.e. transpose(worldToObject 3x3): n * M == transpose(M) * n.
    vec3 nSmooth = normalize((b.x * n0 + b.y * n1 + b.z * n2) * normalToWorld);

    vec3 PpWorld = gl_ObjectToWorldEXT * vec4(Pp, 1.0);

    payload.t      = gl_HitTEXT;
    payload.n      = nSmooth;
    payload.origin = PpWorld + nGeom * 0.005;
    payload.slot   = lod;
    payload.objPos = P;
    payload.instanceId = uint(gl_InstanceCustomIndexEXT) & 0xFFFFu;
}
