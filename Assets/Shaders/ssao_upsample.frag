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

float linearDepth(float depth) {
    // The scene projection, including temporal jitter, does not mix X/Y into clip Z/W.
    return abs((uScene.proj[3].z - depth * uScene.proj[3].w) /
        (depth * uScene.proj[2].w - uScene.proj[2].z));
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
