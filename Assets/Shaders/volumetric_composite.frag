#version 450
#extension GL_GOOGLE_include_directive : require
#include "volumetric_common.glsl"

layout(set = 1, binding = 1) uniform sampler2D sceneColor;
layout(set = 1, binding = 2) uniform sampler2D integratedVolume;
layout(location = 0) out vec4 color;

vec4 scatteringTap(ivec2 ray, ivec2 lastRay, float distance, float depthLimit) {
    vec4 sampleVolume = texelFetch(integratedVolume, clamp(ray, ivec2(0), lastRay), 0);
    float weight = 1.0 - smoothstep(0.0, depthLimit, abs(sampleVolume.a - distance));
    return vec4(sampleVolume.rgb, 1.0) * weight;
}

// Bilinear reconstruction leaves every other row and column aligned with a
// single jittered ray. Use a symmetric footprint for each half-rate phase.
vec3 resolveSunScattering(ivec2 pixel, ivec2 fullSize, float distance) {
    ivec2 lastRay = textureSize(integratedVolume, 0) - 1;
    vec2 position = (vec2(pixel) - 1.0) * 0.5;
    // The last ray can be clamped to an even pixel on odd-sized viewports.
    position = mix(position, vec2(lastRay), equal(pixel, fullSize - 1));
    ivec2 origin = ivec2(floor(position));
    bvec2 aligned = equal(fract(position), vec2(0.0));
    bool center = all(aligned);
    bool edge = aligned.x != aligned.y;
    ivec2 across = aligned.x ? ivec2(1, 0) : ivec2(0, 1);
    ivec2 along = across.yx;
    float limit = max(0.05, distance * 0.04);

    // Ray center: cross with weights 1,3,1 and two unit vertical taps.
    // Between two rays: two 1,2,1 rows. Between four: equal corner weights.
    vec4 sum = scatteringTap(origin, lastRay, distance, limit) * (center ? 3.0 : edge ? 2.0 : 1.0);
    sum += scatteringTap(origin + across, lastRay, distance, limit);
    sum += scatteringTap(origin + along, lastRay, distance, limit) * (edge ? 2.0 : 1.0);
    sum += scatteringTap(origin + (center ? -along : across + along), lastRay, distance, limit);
    sum += scatteringTap(origin - across, lastRay, distance, limit) * (any(aligned) ? 1.0 : 0.0);
    sum += scatteringTap(origin - across + along, lastRay, distance, limit) * (edge ? 1.0 : 0.0);
    float kernelWeight = center ? 7.0 : edge ? 8.0 : 4.0;
    return sum.rgb / max(sum.a, 0.05 * kernelWeight);
}

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    ivec2 fullSize = textureSize(sceneDepth, 0);
    color = texelFetch(sceneColor, pixel, 0);
    float coverage = fog.controls.y > 0.5 ? clamp(color.a, 0.0, 1.0) : 1.0;
    if (coverage <= 0.0) return;

    float distance = volumeRayLength(volumeRay(pixel, fullSize, vec4(0.0)));
    vec3 scattering = (uint(fog.controls.z) & kDirectionalBit) != 0u && volumeStride() == 2
        ? resolveSunScattering(pixel, fullSize, distance)
        : upsampleScattering(integratedVolume, pixel, fullSize, distance, volumeStride());
    color.rgb = min(color.rgb * volumeTransmittance(distance) + scattering * coverage, vec3(kHalfFloatMax));
}
