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
    bool adaptive = (ssgi.flags & ssgiAdaptiveSteps) != 0u;
    if (adaptive) resolved.a = 0.0;
    if (guide.w <= 0.0 || (ssgi.flags & ssgiHistoryValid) == 0u) return;

    vec4 motion = texelFetch(motionVectors, pixel, 0);
    ivec2 previous;
    if (!reprojectGuide(historyGuide, pixel, guide, motion, 0.85, 0.025, previous)) return;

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
    vec4 previousSignal = texelFetch(history, previous, 0);
    vec4 previousValue = clamp(previousSignal, low, high);
    float speedSquared = motionPixelsSquared(motion);
    float weight = mix(0.85, 0.50, clamp(sqrt(speedSquared) / 20.0, 0.0, 1.0));
    resolved = mix(current, previousValue, weight);
    if (adaptive) {
        // Accumulate confidence over multiple stable, reprojected frames.
        // A large neighborhood clamp indicates changing illumination or newly
        // visible geometry and quickly restores the full trace budget.
        vec3 correction = abs(previousSignal.rgb - previousValue.rgb);
        bool agrees = all(lessThanEqual(correction, vec3(0.005) + high.rgb * 0.15));
        resolved.a = speedSquared <= ssgiStableSpeedSquared
            ? clamp(previousSignal.a + (agrees ? 0.25 : -0.5), 0.0, 1.0) : 0.0;
    }
}
