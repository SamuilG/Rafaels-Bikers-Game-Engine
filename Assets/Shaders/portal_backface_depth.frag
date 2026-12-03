#version 450

#include "portal_aperture.glsl"

layout(location = 0) in vec2 surfaceUv;
layout(location = 5) flat in float surfaceAspect;
layout(location = 6) in float clipDistance;

layout(push_constant) uniform PortalBackface {
    mat4 transform;
    vec4 portalParams;
    vec4 clipPlane;
} pc;

void main() {
    if (clipDistance < 0.0) discard;
    vec2 uv = PortalApertureUv(surfaceUv, surfaceAspect);
    if (SamplePortalAperture(uv, pc.portalParams.x, pc.portalParams.y).coverage <= 0.42) discard;
}
