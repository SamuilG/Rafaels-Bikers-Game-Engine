#version 450
#extension GL_GOOGLE_include_directive : require

#include "tonemap.glsl"

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) uniform sampler2D sceneColor;
layout(set = 1, binding = 0) uniform sampler2D sceneDepth;
layout(set = 2, binding = 0) uniform sampler2D sceneSsao;
layout(set = 2, binding = 1) uniform sampler2D headlightScattering;
layout(set = 2, binding = 2) uniform sampler2D playerDepth;
layout(set = 2, binding = 3) uniform sampler2D scanMask;

layout(push_constant) uniform RestrictedVision {
    mat4 worldFromClip;
    vec4 playerPositionAndSrgbOutput;
    vec4 headlight; // Exposure, enabled, input-resolution jitter UV offset.
    vec4 acesCurve;
    vec4 acesOptions;
} pc;

vec3 worldPosition(vec2 ndc, float depth) {
    vec4 world = pc.worldFromClip * vec4(ndc, depth, 1.0);
    return world.xyz / world.w;
}

bool visiblePlayerPixel(ivec2 pixel, vec2 ndc, vec3 scenePosition) {
    float actorDepth = texelFetch(playerDepth, pixel, 0).r;
    if (actorDepth >= 1.0) return false;
    vec3 separation = worldPosition(ndc, actorDepth) - scenePosition;
    // DLSS reconstructs scene depth from jittered lower-resolution input, so
    // its sample can be offset from the unjittered player depth at this pixel.
    bool reconstructedDepth = any(notEqual(pc.headlight.zw, vec2(0.0)));
    float tolerance = reconstructedDepth ? 0.075 : 0.01;
    return dot(separation, separation) <= tolerance * tolerance;
}

void main() {
    const float farRadius = 15.0;
    ivec2 extent = textureSize(sceneDepth, 0);
    ivec2 pixel = clamp(ivec2(uv * vec2(extent)), ivec2(0), extent - 1);
    float depth = texelFetch(sceneDepth, pixel, 0).r;
    bool encoded = pc.playerPositionAndSrgbOutput.w < 0.5;
    bool scanMaskActive = pc.acesOptions.w != 0.0;
    vec2 effectUv = uv + pc.headlight.zw;
    vec3 visibleColor = vec3(0.0);
    float sceneCoverage = 0.0;
    if (depth < 1.0) {
        vec2 depthUv = (vec2(pixel) + 0.5) / vec2(extent);
        vec2 ndc = depthUv * 2.0 - 1.0;
        vec3 scenePosition = worldPosition(ndc, depth);
        if (visiblePlayerPixel(pixel, ndc, scenePosition)) {
            sceneCoverage = 1.0;
        } else if (!scanMaskActive) {
            float distanceFromPlayer = distance(scenePosition, pc.playerPositionAndSrgbOutput.xyz);
            if (distanceFromPlayer < farRadius) {
                float depthShade = 1.0 - smoothstep(0.0, farRadius, distanceFromPlayer);
                float aoVisibility = texture(sceneSsao, effectUv).r;
                visibleColor = vec3(depthShade * (1.0 - aoVisibility));
            }
        }
    }
    if (scanMaskActive && sceneCoverage == 0.0) sceneCoverage = texture(scanMask, uv).r;
    if (sceneCoverage > 0.0) {
        vec3 surfaceColor = texture(sceneColor, uv).rgb;
        visibleColor = sceneCoverage * (encoded ? srgbToLinear(surfaceColor) : surfaceColor);
    }
    if (pc.headlight.y > 0.0) {
        vec3 scattering = texture(headlightScattering, effectUv).rgb * pc.headlight.x;
        visibleColor += pc.acesOptions.y > 0.5 ? toneMapAces(scattering, pc.acesCurve, pc.acesOptions.x)
            : clamp(scattering, 0.0, 1.0);
    }
    color = vec4(encoded ? linearToSrgb(visibleColor) : visibleColor, 1.0);
}
