#version 450
#extension GL_GOOGLE_include_directive : require
#include "volumetric_common.glsl"

layout(set = 1, binding = 1) uniform sampler2D sceneColor;
layout(set = 1, binding = 2) uniform sampler2D integratedVolume;
layout(location = 0) out vec4 color;

vec3 upsampleScattering(ivec2 pixel, ivec2 fullSize, float centerDistance) {
    ivec2 halfSize = textureSize(integratedVolume, 0);
    vec2 halfPosition = (vec2(pixel) - 1.0) * 0.5;
    // The last sample in an odd-sized image is clamped to the final full-resolution pixel.
    if ((fullSize.x & 1) != 0 && pixel.x == fullSize.x - 1) halfPosition.x = float(halfSize.x - 1);
    if ((fullSize.y & 1) != 0 && pixel.y == fullSize.y - 1) halfPosition.y = float(halfSize.y - 1);
    ivec2 origin = ivec2(floor(halfPosition));
    vec2 fraction = fract(halfPosition);
    float depthLimit = max(0.05, centerDistance * 0.04);
    vec3 sum = vec3(0.0);
    float weightSum = 0.0;
    for (int y = 0; y <= 1; ++y) {
        for (int x = 0; x <= 1; ++x) {
            ivec2 tap = clamp(origin + ivec2(x, y), ivec2(0), halfSize - 1);
            vec4 sampleVolume = texelFetch(integratedVolume, tap, 0);
            float depthWeight = 1.0 - smoothstep(0.0, depthLimit, abs(sampleVolume.a - centerDistance));
            vec2 bilinear = mix(1.0 - fraction, fraction, vec2(x, y));
            float weight = depthWeight * bilinear.x * bilinear.y;
            sum += sampleVolume.rgb * weight;
            weightSum += weight;
        }
    }
    // Thin geometry may have no matching half-resolution ray. Avoid borrowing
    // a distant ray's shafts while retaining exact extinction in the caller.
    return sum / max(weightSum, 0.05);
}

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    ivec2 fullSize = textureSize(sceneDepth, 0);
    color = texelFetch(sceneColor, pixel, 0);
    float coverage = fog.controls.y > 0.5 ? clamp(color.a, 0.0, 1.0) : 1.0;
    if (coverage <= 0.0) return;

    float distance = volumeRay(pixel, fullSize).w;
    vec3 scattering = upsampleScattering(pixel, fullSize, distance);
    color.rgb = min(color.rgb * volumeTransmittance(distance) + scattering * coverage, vec3(kHalfFloatMax));
}
