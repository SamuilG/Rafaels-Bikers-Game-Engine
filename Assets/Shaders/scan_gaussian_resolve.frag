#version 460
#extension GL_GOOGLE_include_directive : require
#include "scan_gaussian_common.glsl"
#include "tonemap.glsl"

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 0) uniform sampler2D fullAccumulation;
layout(set = 0, binding = 1) uniform sampler2D fullGuide;
layout(set = 0, binding = 2) uniform sampler2D halfColor;
layout(set = 0, binding = 3) uniform sampler2D halfGuide;
layout(set = 0, binding = 4) uniform sampler2D occluderDepth;

layout(push_constant) uniform GaussianResolve {
    vec2 depthMapping;
    uint srgbOutput;
    uint backdrop;
} pc;

bool passesOccluder(float distance, float depth) {
    if (depth >= 1.0) return true;
    float inverseDepthTerm = pc.depthMapping.y / distance;
    // Match the point raster bias and allow for the rounding of the half-float guide.
    float tolerance = 2e-6 + 0.00055 * abs(inverseDepthTerm);
    return pc.depthMapping.x + inverseDepthTerm <= depth + tolerance;
}

vec4 resolveSplat(ivec2 pixel, vec4 full) {
    vec4 resolved = vec4(full.rgb * full.a, full.a);
    float sparseMix = 1.0 - smoothstep(0.25, 0.86, full.a);
    if (sparseMix <= 0.0) return resolved;
    vec2 fullDepths = full.a > 0.0 ? texelFetch(fullGuide, pixel, 0).xy : vec2(EmptyViewDistance, 0.0);
    float fullNearest = fullDepths.x;
    if (hasScanDepth(fullNearest) && -fullDepths.y - fullNearest > sameLayerTolerance(fullNearest)) return resolved;

    // Bilinear weights are applied to matching scan layers, never to depth itself.
    vec2 halfTexel = 0.5 * gl_FragCoord.xy - 0.5;
    ivec2 anchor = ivec2(floor(halfTexel));
    vec2 fraction = fract(halfTexel);
    ivec2 extent = textureSize(halfGuide, 0);
    float depth = texelFetch(occluderDepth, pixel, 0).r;
    float nearest = EmptyViewDistance;
    vec4 guides[4];
    ivec2 pixels[4];
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            int index = x + 2 * y;
            pixels[index] = clamp(anchor + ivec2(x, y), ivec2(0), extent - 1);
            guides[index] = texelFetch(halfGuide, pixels[index], 0);
            if (guides[index].w <= 0.0 || !passesOccluder(guides[index].z, depth)) {
                guides[index].w = 0.0;
                continue;
            }
            nearest = min(nearest, guides[index].x);
        }
    }
    if (!hasScanDepth(nearest)) return resolved;
    if (hasScanDepth(fullNearest)) nearest = fullNearest;

    vec4 coarse = vec4(0.0);
    float spatialSum = 0.0;
    float density = 0.0;
    float confidence = 0.0;
    float tolerance = sameLayerTolerance(nearest);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            int index = x + 2 * y;
            vec4 sampleGuide = guides[index];
            if (sampleGuide.w <= 0.0 || abs(sampleGuide.x - nearest) > tolerance
                || sampleGuide.z - nearest > tolerance) continue;
            float spatial = (x == 0 ? 1.0 - fraction.x : fraction.x) * (y == 0 ? 1.0 - fraction.y : fraction.y);
            vec4 sampleColor = texelFetch(halfColor, pixels[index], 0);
            coarse += vec4(sampleColor.rgb * sampleColor.a, sampleColor.a) * spatial;
            density += spatial * sampleGuide.y;
            confidence += spatial * sampleGuide.w;
            spatialSum += spatial;
        }
    }
    if (spatialSum <= 0.0) return resolved;

    sparseMix *= 1.0 - smoothstep(0.16, 0.42, density / spatialSum);
    sparseMix *= mix(0.45, 0.85, confidence / spatialSum);
    return mix(resolved, coarse, sparseMix);
}

vec3 outputRgb(vec3 color) {
    return pc.srgbOutput == 0u ? linearToSrgb(color) : color;
}

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec4 full = normalizedSplat(texelFetch(fullAccumulation, pixel, 0));
    vec4 cloud = resolveSplat(pixel, full);
    if (cloud.a <= 0.0 && pc.backdrop == 0u) discard;

    // The destination blend uses premultiplied RGB, in the same encoding as the target.
    vec3 rgb = cloud.a > 0.0 ? outputRgb(cloud.rgb / cloud.a) * cloud.a : vec3(0.0);
    float alpha = cloud.a;
    if (pc.backdrop != 0u) {
        float backdropOpacity = mix(0.84, 0.94, smoothstep(0.18, 1.27, length(2.0 * uv - 1.0)));
        float visibleBackdrop = (1.0 - alpha) * backdropOpacity;
        rgb += outputRgb(vec3(0.005, 0.009, 0.016)) * visibleBackdrop;
        alpha += visibleBackdrop;
    }
    outColor = vec4(rgb, alpha);
}
