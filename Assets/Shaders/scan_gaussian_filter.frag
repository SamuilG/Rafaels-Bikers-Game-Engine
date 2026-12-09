#version 460
#extension GL_GOOGLE_include_directive : require
#include "scan_gaussian_common.glsl"

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 filteredColor;
layout(location = 1) out vec4 filteredGuide;
layout(set = 0, binding = 0) uniform sampler2D fullAccumulation;
layout(set = 0, binding = 1) uniform sampler2D fullGuide;

void main() {
    ivec2 anchor = 2 * ivec2(gl_FragCoord.xy);
    ivec2 extent = textureSize(fullGuide, 0);
    float nearCore = EmptyViewDistance;
    float nearSupport = EmptyViewDistance;
    vec3 guides[16];
    float spatialWeights[16];
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            int index = x + 4 * y;
            ivec2 pixel = anchor + ivec2(x - 1, y - 1);
            bool inside = all(greaterThanEqual(pixel, ivec2(0))) && all(lessThan(pixel, extent));
            guides[index] = inside ? texelFetch(fullGuide, pixel, 0).xyz : vec3(EmptyViewDistance, 0.0, 1.0);
            bool coreX = x == 1 || x == 2;
            bool coreY = y == 1 || y == 2;
            spatialWeights[index] = inside ? (coreX ? 1.0 : 0.28) * (coreY ? 1.0 : 0.28) : 0.0;
            float depth = guides[index].x;
            if (hasScanDepth(depth)) {
                nearSupport = min(nearSupport, depth);
                if (coreX && coreY) nearCore = min(nearCore, depth);
            }
        }
    }

    filteredColor = vec4(0.0);
    filteredGuide = vec4(0.0);
    float nearest = hasScanDepth(nearCore) ? nearCore : nearSupport;
    if (!hasScanDepth(nearest)) return;

    float tolerance = sameLayerTolerance(nearest);
    vec3 weightedColor = vec3(0.0);
    float spatialSum = 0.0;
    float opacitySum = 0.0;
    float uniqueCenters = 0.0;
    float coherentSupport = 0.0;
    float peakOpacity = 0.0;
    float farthest = nearest;
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            int index = x + 4 * y;
            vec3 sampleGuide = guides[index];
            float spatial = spatialWeights[index];
            spatialSum += spatial;
            // A single full-resolution pixel may contain multiple layers. Keep its raw
            // color in the resolve, but don't spread that mixed color to nearby pixels.
            if (!hasScanDepth(sampleGuide.x) || abs(sampleGuide.x - nearest) > tolerance
                || -sampleGuide.y - nearest > tolerance || -sampleGuide.y - sampleGuide.x > tolerance) continue;

            vec4 sampleColor = normalizedSplat(texelFetch(fullAccumulation, anchor + ivec2(x - 1, y - 1), 0));
            if (sampleColor.a <= 0.0) continue;
            float weightedOpacity = spatial * sampleColor.a;
            weightedColor += sampleColor.rgb * weightedOpacity;
            opacitySum += weightedOpacity;
            uniqueCenters += spatial * (1.0 - sampleGuide.z);
            coherentSupport += spatial;
            peakOpacity = max(peakOpacity, sampleColor.a);
            farthest = max(farthest, -sampleGuide.y);
        }
    }
    if (opacitySum <= 0.0) return;

    float opacity = min(1.0, 1.32 * opacitySum / spatialSum);
    float centerDensity = clamp(uniqueCenters / spatialSum, 0.0, 1.0);
    float confidence = clamp(peakOpacity + 0.25 * coherentSupport / spatialSum, 0.0, 1.0);
    filteredColor = vec4(weightedColor / opacitySum, opacity);
    filteredGuide = vec4(nearest, centerDensity, farthest, confidence);
}
