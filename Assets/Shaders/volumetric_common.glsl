#ifndef STEER_VOLUMETRIC_COMMON_GLSL
#define STEER_VOLUMETRIC_COMMON_GLSL

layout(set = 1, binding = 0) uniform sampler2D sceneDepth;
layout(push_constant) uniform VolumetricParameters {
    mat4 inverseViewProjection;
    vec4 cameraPosition;
    vec4 medium;   // Extinction density, scattering strength, anisotropy, maximum ray distance.
    vec4 controls; // Step count, editor backdrop flag, spotlight bitmask, reserved.
} fog;

const float kHalfFloatMax = 65504.0;

ivec2 volumeSamplePixel(ivec2 halfPixel, ivec2 fullSize) {
    return min(halfPixel * 2 + 1, fullSize - 1);
}

vec4 volumeRay(ivec2 pixel, ivec2 fullSize) {
    float deviceDepth = texelFetch(sceneDepth, pixel, 0).r;
    vec2 ndc = 2.0 * (vec2(pixel) + 0.5) / vec2(fullSize) - 1.0;
    vec4 world = fog.inverseViewProjection * vec4(ndc, deviceDepth, 1.0);
    vec3 relative = world.xyz - fog.cameraPosition.xyz * world.w;
    float relativeLength = length(relative);
    float distance = deviceDepth >= 1.0 ? fog.medium.w :
        min(relativeLength / max(abs(world.w), 1.0e-8), fog.medium.w);
    return vec4(relative / max(relativeLength, 1.0e-8), max(distance, 0.0));
}

float volumeTransmittance(float distance) {
    return exp(-max(fog.medium.x, 0.0) * distance);
}

#endif
