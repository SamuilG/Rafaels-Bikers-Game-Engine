#version 460
#extension GL_GOOGLE_include_directive : require
#include "ssao_geometry.glsl"

layout(location = 0) out float oAoColor;

layout(set = 0, binding = 0) uniform sampler2D uDepthMap;
layout(set = 0, binding = 1) uniform sampler2D uNormalMap;
layout(set = 0, binding = 2) uniform sampler2D uHalfAoMap;
layout(set = 0, binding = 3) uniform SceneUniforms {
    mat4 view;
    mat4 proj;
} uScene;
layout(push_constant) uniform AoUpsampleParameters {
    uint filterGtao;
} pc;

float linearDepth(float depth) {
    // The scene projection, including temporal jitter, does not mix X/Y into clip Z/W.
    return abs((uScene.proj[3].z - depth * uScene.proj[3].w) /
        (depth * uScene.proj[2].w - uScene.proj[2].z));
}

vec3 viewPosition(ivec2 pixel, float depth, vec2 ndcPerPixel, mat4 inverseProjection) {
    vec2 ndc = (vec2(pixel) + 0.5) * ndcPerPixel - 1.0;
    vec4 position = inverseProjection * vec4(ndc, depth, 1.0);
    return position.xyz / position.w;
}

float resolveGtao(ivec2 pixel, ivec2 fullSize, ivec2 halfSize, float depth, vec3 normal) {
    mat4 inverseProjection = inverse(uScene.proj);
    mat3 viewRotation = mat3(uScene.view);
    vec2 ndcPerPixel = 2.0 / vec2(fullSize);
    vec3 center = viewPosition(pixel, depth, ndcPerPixel, inverseProjection);
    vec3 centerNormal = normalize(viewRotation * normal);
    float planeLimit = max(0.015, abs(center.z) * 0.005);
    float depthLimit = max(0.12, abs(center.z) * 0.12);
    ivec2 origin = ivec2(floor((vec2(pixel) - 1.0) * 0.5)) - 1;

    float ao = 0.0;
    float totalWeight = 0.0;
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            ivec2 tap = origin + ivec2(x, y);
            // Skip invalid taps so border representatives are weighted only once.
            if (any(lessThan(tap, ivec2(0))) || any(greaterThanEqual(tap, halfSize))) continue;
            ivec2 guide = ssaoFullPixel(tap, fullSize);
            vec2 spatial = max(1.0 - abs(vec2(guide - pixel)) * 0.25, 0.0);
            float weight = spatial.x * spatial.y;
            if (weight <= 0.0) continue;

            float guideDepth = texelFetch(uDepthMap, guide, 0).r;
            if (guideDepth >= 1.0) continue;
            vec3 delta = viewPosition(guide, guideDepth, ndcPerPixel, inverseProjection) - center;
            if (abs(delta.z) >= depthLimit) continue;

            vec3 guideNormal = texelFetch(uNormalMap, guide, 0).xyz;
            if (dot(guideNormal, guideNormal) < 0.01) continue;
            guideNormal = normalize(guideNormal);
            float normalWeight = smoothstep(0.8, 0.98, dot(normal, guideNormal));
            if (normalWeight <= 0.0) continue;

            // Point-to-plane distance keeps samples on sloped surfaces within the filter.
            float planeDistance = max(abs(dot(delta, centerNormal)), abs(dot(delta, viewRotation * guideNormal)));
            weight *= normalWeight * (1.0 - smoothstep(planeLimit * 0.5, planeLimit, planeDistance));
            weight *= 1.0 - smoothstep(depthLimit * 0.5, depthLimit, abs(delta.z));
            if (weight <= 0.0) continue;
            ao += texelFetch(uHalfAoMap, tap, 0).r * weight;
            totalWeight += weight;
        }
    }
    return totalWeight > 0.001 ? ao / totalWeight : 1.0;
}

void main() {
    ivec2 fullSize = textureSize(uDepthMap, 0);
    ivec2 halfSize = textureSize(uHalfAoMap, 0);
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(uDepthMap, pixel, 0).r;
    vec3 normal = texelFetch(uNormalMap, pixel, 0).xyz;
    if (depth >= 1.0 || dot(normal, normal) < 0.01) {
        oAoColor = 1.0;
        return;
    }

    if (pc.filterGtao != 0u) {
        oAoColor = resolveGtao(pixel, fullSize, halfSize, depth, normalize(normal));
        return;
    }

    float centerDepth = linearDepth(depth);
    float depthLimit = max(0.03, centerDepth * 0.02);
    normal = normalize(normal);

    // The last representative can be one pixel from its neighbor at odd extents.
    ivec2 origin = ivec2(floor((vec2(pixel) - 1.0) * 0.5));
    ivec2 low = clamp(origin, ivec2(0), halfSize - 1);
    ivec2 high = clamp(origin + 1, ivec2(0), halfSize - 1);
    ivec2 lowCenter = ssaoFullPixel(low, fullSize);
    ivec2 highCenter = ssaoFullPixel(high, fullSize);
    vec2 fraction = clamp(vec2(pixel - lowCenter) / vec2(max(highCenter - lowCenter, ivec2(1))), 0.0, 1.0);

    float ao = 0.0;
    float totalWeight = 0.0;
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            ivec2 tap = ivec2(x == 0 ? low.x : high.x, y == 0 ? low.y : high.y);
            vec2 spatial = mix(1.0 - fraction, fraction, vec2(x, y));
            float weight = spatial.x * spatial.y;
            if (weight <= 0.0) continue;

            ivec2 guide = ssaoFullPixel(tap, fullSize);
            float guideDepth = texelFetch(uDepthMap, guide, 0).r;
            if (guideDepth >= 1.0) continue;
            float difference = abs(centerDepth - linearDepth(guideDepth));
            if (difference >= depthLimit) continue;

            vec3 guideNormal = texelFetch(uNormalMap, guide, 0).xyz;
            if (dot(guideNormal, guideNormal) < 0.01) continue;
            weight *= (1.0 - smoothstep(depthLimit * 0.5, depthLimit, difference)) *
                smoothstep(0.7, 0.95, dot(normal, normalize(guideNormal)));
            ao += texelFetch(uHalfAoMap, tap, 0).r * weight;
            totalWeight += weight;
        }
    }

    // A surface missed by the trace grid receives neutral AO instead of its neighbor's.
    oAoColor = totalWeight > 0.001 ? ao / totalWeight : 1.0;
}
