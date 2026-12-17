#version 450
#extension GL_GOOGLE_include_directive : require
#include "environment.glsl"

layout(location = 0) in vec3 inUVW;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 0) uniform EnvironmentSettings {
    layout(offset = 1568) vec4 iblParams;
    layout(offset = 1584) vec4 environmentTint;
} uEnvironment;

// Camera-visible sky only. Leave the linear environment shared by GI and IBL untouched.
layout(push_constant) uniform Background { float ev; } background;
layout(set = 0, binding = 1) uniform samplerCube skyboxSampler; 

void main() {
    vec3 direction = environmentDirection(inUVW, uEnvironment.iblParams.w);
    vec3 radiance = environmentColor(texture(skyboxSampler, direction).rgb, uEnvironment.environmentTint);
    float gain = max(uEnvironment.iblParams.x, 0.0) * exp2(background.ev);
    outColor = vec4(min(radiance * gain, vec3(65504.0)), 1.0);
}
