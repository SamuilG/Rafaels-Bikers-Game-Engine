#version 450
#extension GL_GOOGLE_include_directive : require
#define SUN_VIEW_BINDING 0
#include "sun_view.glsl"

layout(location = 0) in vec3 inUVW;
layout(location = 0) out vec4 outColor;

// Camera-visible sky only. Leave the linear environment shared by GI and IBL untouched.
layout(push_constant) uniform Background { float ev; } background;
layout(set = 0, binding = 1) uniform samplerCube skyboxSampler; 

vec3 visibleSun(vec3 direction, float pixel) {
    if (!sunAboveHorizon() || direction.y <= 0.0 || sky.sunDisk.y <= 0.0) return vec3(0.0);
    // Chord distance stays well conditioned for sub-degree apparent sizes.
    float d = length(direction - sky.lightPos.xyz);
    float radius = sky.sunDisk.x;
    float aa = max(pixel * 0.58, 0.00001);
    float disk = 1.0 - smoothstep(radius - aa, radius + aa, d);
    float r = d / radius;
    float limb = 0.55 + 0.45 * sqrt(max(0.0, 1.0 - r * r));
    float halo = 0.0;
    if (r < 45.0 && sky.sunDisk.z > 0.0) {
        float edge = max(r - 1.0, 0.0);
        halo = (2.6 * exp(-1.5 * edge) + 0.43 / (1.0 + 0.09 * edge * edge))
            * (1.0 - smoothstep(25.0, 45.0, r)) * sky.sunDisk.z;
    }
    return solarSource() * sky.sunDisk.y * (70.0 * disk * limb + halo);
}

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
