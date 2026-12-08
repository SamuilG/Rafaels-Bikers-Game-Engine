#ifndef STEER_VOLUMETRIC_COMMON_GLSL
#define STEER_VOLUMETRIC_COMMON_GLSL

layout(set = 1, binding = 0) uniform sampler2D sceneDepth;
layout(push_constant) uniform VolumetricParameters {
    mat4 inverseViewProjection;
    vec4 cameraPosition;
    vec4 medium;   // Extinction density, scattering strength, anisotropy, maximum ray distance.
    vec4 controls; // Step count, editor backdrop flag, volume light bitmask, optional ray stride.
    vec4 restrictionCenterAndRadius;
} fog;

const float kHalfFloatMax = 65504.0;
const uint kDirectionalBit = 1u << 23u;

int volumeStride() {
    return max(2, int(fog.controls.w));
}

ivec2 volumeSamplePixel(ivec2 volumePixel, ivec2 fullSize, int stride) {
    return min(volumePixel * stride + stride / 2, fullSize - 1);
}

struct VolumeRay {
    vec3 direction;
    float start;
    float end;
};

VolumeRay volumeRay(ivec2 pixel, ivec2 fullSize, vec4 clipPlane) {
    float deviceDepth = texelFetch(sceneDepth, pixel, 0).r;
    vec2 ndc = 2.0 * (vec2(pixel) + 0.5) / vec2(fullSize) - 1.0;
    vec4 world = fog.inverseViewProjection * vec4(ndc, deviceDepth, 1.0);
    vec3 relative = world.xyz - fog.cameraPosition.xyz * world.w;
    float relativeLength = length(relative);
    vec3 direction = relative / max(relativeLength, 1.0e-8);
    float start = 0.0;
    float end = deviceDepth >= 1.0 ? 1.0e30 : relativeLength / max(abs(world.w), 1.0e-8);
    // A linked view is only responsible for the medium beyond its visible exit.
    float signedOrigin = dot(clipPlane, vec4(fog.cameraPosition.xyz, 1.0));
    float rate = dot(clipPlane.xyz, direction);
    if (rate > 1.0e-6) start = max(start, -signedOrigin / rate);
    else if (rate < -1.0e-6) end = min(end, -signedOrigin / rate);
    else if (signedOrigin < 0.0) end = 0.0;
    float radius = fog.restrictionCenterAndRadius.w;
    if (radius > 0.0) {
        vec3 offset = fog.cameraPosition.xyz - fog.restrictionCenterAndRadius.xyz;
        float alongRay = dot(offset, direction);
        float discriminant = alongRay * alongRay + radius * radius - dot(offset, offset);
        if (discriminant <= 0.0) return VolumeRay(direction, 0.0, 0.0);
        float span = sqrt(discriminant);
        start = max(start, -alongRay - span);
        end = min(end, -alongRay + span);
    }
    return VolumeRay(direction, start, max(start, min(end, start + fog.medium.w)));
}

float volumeRayLength(VolumeRay ray) {
    return ray.end - ray.start;
}

float volumeTransmittance(float distance) {
    return exp(-max(fog.medium.x, 0.0) * distance);
}

vec3 upsampleScattering(sampler2D integratedVolume, ivec2 pixel, ivec2 fullSize, float centerDistance, int stride) {
    ivec2 volumeSize = textureSize(integratedVolume, 0);
    vec2 volumePosition = (vec2(pixel) - float(stride / 2)) / float(stride);
    // The final ray center can be clamped inward on non-divisible render sizes.
    if (pixel.x == fullSize.x - 1) volumePosition.x = float(volumeSize.x - 1);
    if (pixel.y == fullSize.y - 1) volumePosition.y = float(volumeSize.y - 1);
    ivec2 origin = ivec2(floor(volumePosition));
    vec2 fraction = fract(volumePosition);
    float depthLimit = max(0.05, centerDistance * 0.04);
    vec3 sum = vec3(0.0);
    float weightSum = 0.0;
    for (int y = 0; y <= 1; ++y) {
        for (int x = 0; x <= 1; ++x) {
            ivec2 tap = clamp(origin + ivec2(x, y), ivec2(0), volumeSize - 1);
            vec4 sampleVolume = texelFetch(integratedVolume, tap, 0);
            float depthWeight = 1.0 - smoothstep(0.0, depthLimit, abs(sampleVolume.a - centerDistance));
            vec2 bilinear = mix(1.0 - fraction, fraction, vec2(x, y));
            float weight = depthWeight * bilinear.x * bilinear.y;
            sum += sampleVolume.rgb * weight;
            weightSum += weight;
        }
    }
    // Thin geometry may have no matching ray. Preserve its own extinction.
    return sum / max(weightSum, 0.05);
}

#endif
