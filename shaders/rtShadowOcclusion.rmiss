#version 460
#extension GL_EXT_ray_tracing : require

// Phase 25 - shadow-ray miss (miss index 1): nothing between the surface
// and the light, so the point is lit. Raygen pre-sets the payload to 0;
// with closest-hit skipped, this is the only shader that writes it.

layout(location = 1) rayPayloadInEXT float visible;

void main()
{
    visible = 1.0;
}
