#pragma once
#include <glm/glm.hpp>

// std140 layout: vec4s are 16-byte aligned/sized and mat4 is a natural
// 16-byte-aligned block of 4 vec4 columns, so GLM's layout already
// satisfies std140 with zero padding - no manual alignment needed even
// with the vec4/mat4/vec4 mix below.
struct SceneData
{
    glm::vec4 lightDirection; // xyz = direction light travels, w unused
    glm::vec4 lightColor;     // rgb = color, a = intensity
    glm::vec4 cameraPos;      // xyz = world-space camera position, w unused
    glm::mat4 lightViewProj;  // directional light's orthographic view-proj, for shadow sampling
    glm::vec4 shadowParams;   // x = shadow bias, runtime-tunable via ImGui.
                              // y/z = sceneColorTarget_'s width/height in
                              // pixels (Phase 23 M1) - triangle_refractive.frag
                              // divides gl_FragCoord.xy by this to get the
                              // screen UV it samples sceneColorCopy_ at; w
                              // = 1.0 when RT shadows are active this frame,
                              // 2.0 = active + tint shadow-map fallback pixels
                              // (Phase 25, pbr.glsl sceneShadow()). Same "reuse an idle vec4 slot"
                              // pattern §43 used for InstanceData.position.w.
};
static_assert(sizeof(SceneData) == 128, "SceneData must be 128 bytes (4 x vec4 + mat4) to match std140 GLSL layout");

// Push constant blocks follow Vulkan's extended alignment rules (effectively
// std430); since every member here is already vec4, std140 and std430 agree
// for this struct, so this layout matches the GLSL push_constant block exactly.
struct MaterialPushConstants
{
    glm::vec4 albedo;            // rgb used, a = opacity (see VulkanContext::gridAlpha() / §43)
    glm::vec4 metallicRoughness; // x = metallic, y = roughness,
                                 // z = use texture maps (1.0) vs. flat
                                 // push-constant-only shading (0.0) - see
                                 // VulkanContext::texturesEnabled() / §44,
                                 // w = index of refraction (Phase 23 M1,
                                 // triangle_refractive.frag only) - see
                                 // VulkanContext::refractionIOR()
};
static_assert(sizeof(MaterialPushConstants) == 32, "MaterialPushConstants must be 32 bytes (2 x vec4)");
