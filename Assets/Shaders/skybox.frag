#version 450
#extension GL_GOOGLE_include_directive : require
#define SUN_VIEW_BINDING 0
#include "sun_view.glsl"

layout(location = 0) in vec3 inUVW;
layout(location = 0) out vec4 outColor;

// Camera-visible sky only. Leave the linear environment shared by GI and IBL untouched.
layout(push_constant) uniform Background { float ev; } background;
layout(set = 0, binding = 1) uniform samplerCube skyboxSampler; 

#include "sky_background.glsl"

void main() {
    vec3 direction = normalize(inUVW);
    float footprint = max(length(dFdx(direction)), length(dFdy(direction)));
    vec3 disk = visibleSun(direction, footprint);
    vec3 radiance;
    if (sky.atmosphere.sun.w > 0.0) {
        radiance = skyRadiance(sky.atmosphere, sky.cameraPos.xyz, direction, footprint, disk);
    } else {
        // Rotate the picture independently of the world-space light.
        radiance = texture(skyboxSampler, environmentDirection(inUVW, sky.iblParams.w)).rgb + disk;
    }
    radiance = environmentColor(radiance, sky.environmentTint);
    float gain = max(sky.iblParams.x, 0.0) * exp2(background.ev);
    outColor = vec4(min(radiance * gain, vec3(65504.0)), 1.0);
}
