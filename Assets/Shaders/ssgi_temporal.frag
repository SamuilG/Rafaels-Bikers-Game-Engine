#version 450
#extension GL_GOOGLE_include_directive : require
#include "ssgi_common.glsl"

layout(set = 0, binding = 4) uniform sampler2D rawIndirect;
layout(set = 0, binding = 5) uniform sampler2D motionVectors;
layout(set = 0, binding = 6) uniform sampler2D history;
layout(set = 0, binding = 7) uniform sampler2D historyGuide;
layout(location = 0) out vec4 resolved;
layout(location = 1) out vec4 guide;

void main() {
    ivec2 halfPixel = ivec2(gl_FragCoord.xy);
    ivec2 pixel = ssgiFullPixel(halfPixel);
    ivec2 size = textureSize(rawIndirect, 0);
    guide = surfaceGuide(pixel);
    vec4 current = texelFetch(rawIndirect, halfPixel, 0);
    resolved = current;
    if (guide.w <= 0.0 || (ssgi.flags & 1u) == 0u) return;

    vec4 motion = texelFetch(motionVectors, pixel, 0);
    vec2 previousUv = ssgiUv(pixel) + motion.xy;
    if (motion.w < 0.5 || any(lessThan(previousUv, vec2(0.0))) ||
        any(greaterThanEqual(previousUv, vec2(1.0)))) return;
    // Map through the full-resolution grid to handle odd target sizes.
    ivec2 previous = ivec2(previousUv * vec2(ssgiSize())) / 2;
    vec4 previousGuide = texelFetch(historyGuide, previous, 0);
    if (previousGuide.w <= 0.0 || dot(guide.xyz, previousGuide.xyz) < 0.85 ||
        abs(motion.z - previousGuide.w) > max(0.035, motion.z * 0.025)) return;

    vec4 low = current;
    vec4 high = current;
    for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
        if (x == 0 && y == 0) continue;
        ivec2 tap = clamp(halfPixel + ivec2(x, y), ivec2(0), size - 1);
        if (guideWeight(guide, surfaceGuide(ssgiFullPixel(tap))) < 0.25) continue;
        vec4 sampleValue = texelFetch(rawIndirect, tap, 0);
        low = min(low, sampleValue);
        high = max(high, sampleValue);
    }
    vec4 previousValue = clamp(texelFetch(history, previous, 0), low, high);
    float speed = length(motion.xy * vec2(ssgiSize()));
    float weight = mix(0.85, 0.50, clamp(speed / 20.0, 0.0, 1.0));
    resolved = mix(current, previousValue, weight);
}
