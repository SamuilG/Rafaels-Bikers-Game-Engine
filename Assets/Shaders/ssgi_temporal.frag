#version 450
#extension GL_GOOGLE_include_directive : require
#include "ssgi_common.glsl"

layout(set = 0, binding = 4) uniform sampler2D rawIndirect;
layout(set = 0, binding = 5) uniform sampler2D motionVectors;
layout(set = 0, binding = 6) uniform sampler2D history;
layout(set = 0, binding = 7) uniform sampler2D historyGuide;
layout(location = 0) out vec4 resolved;
layout(location = 1) out vec4 guide;

// GI history samples lie on full-resolution pixels 1, 3, 5, ... . Rounding
// projected UVs to 2x2 blocks shifts the history by a whole texel under +0.5
// pixel jitter. Interpolate about the actual centers and validate each tap.
float sampleHistory(ivec2 pixel, vec4 motion, vec4 surface, out vec4 signal, out float trust) {
    vec2 size = vec2(ssgiSize());
    vec2 p = vec2(pixel) + motion.xy * size;
    if (!(motion.w >= 0.5 && motion.z > 0.0) ||
        !all(greaterThanEqual(p, vec2(-0.5))) || !all(lessThan(p, size - 0.5))) return 0.0;

    vec2 grid = ssgiHalfGrid(p);
    vec2 f = fract(grid);
    vec4 sum = vec4(0.0);
    trust = 0.0;
    float support = 0.0;
    for (int y = 0; y <= 1; ++y) for (int x = 0; x <= 1; ++x) {
        vec2 bilinear = mix(1.0 - f, f, vec2(x, y));
        float w = bilinear.x * bilinear.y;
        if (w <= 0.0) continue;
        ivec2 tap = ivec2(grid) + ivec2(x, y);
        vec4 old = texelFetch(historyGuide, tap, 0);
        if (!acceptsGiHistory(old, surface.xyz, motion.z)) continue;
        vec4 stored = texelFetch(history, tap, 0);
        sum += historyLight(stored) * w;
        trust += historyTrust(stored.a) * w;
        support += w;
    }
    signal = sum / max(support, 1e-5);
    trust /= max(support, 1e-5);
    return smoothstep(0.0, usesRtgi() ? 0.35 : 0.5, support);
}

// Gather unmodulated irradiance and blocked solid angle before they enter
// history. A freshly exposed pixel no longer has to trust one binary sky
// sample, and reprojection cannot accumulate a raw firefly for many frames.
vec4 gatherRtgi(ivec2 pixel, ivec2 size, vec4 center, vec4 current, out float isolation) {
    vec4 sum = current;
    float peak = rtgiLuma(current.rgb);
    float total = 1.0;
    const ivec2 offsets[4] = ivec2[4](ivec2(1,0), ivec2(-1,0), ivec2(0,1), ivec2(0,-1));
    for (int i = 0; i < 4; ++i) {
        ivec2 tap = pixel + offsets[i];
        if (any(lessThan(tap, ivec2(0))) || any(greaterThanEqual(tap, size))) continue;
        vec4 other = surfaceGuide(ssgiFullPixel(tap));
        float depth = 1.0 - smoothstep(0.01, 0.04, abs(center.w - other.w) / max(center.w, 0.5));
        float w = depth * smoothstep(0.50, 0.92, dot(center.xyz, other.xyz));
        vec4 value = texelFetch(rawIndirect, tap, 0) * w;
        peak = max(peak, rtgiLuma(value.rgb));
        sum += value;
        total += w;
    }
    isolation = rtgiIsolatedHit(peak, rtgiLuma(sum.rgb));
    return sum / total;
}

void main() {
    ivec2 halfPixel = ivec2(gl_FragCoord.xy);
    ivec2 pixel = ssgiFullPixel(halfPixel);
    ivec2 size = textureSize(rawIndirect, 0);
    guide = surfaceGuide(pixel);
    vec4 current = texelFetch(rawIndirect, halfPixel, 0);
    resolved = current;
    if (usesRtgi()) {
        if (guide.w <= 0.0) return;
        float isolation;
        current = gatherRtgi(halfPixel, size, guide, current, isolation);
        vec4 old = vec4(0);
        float age = 0.0, confidence = 0.0;
        float weight = ssgi.viewAxes[1].w;
        if ((ssgi.flags & ssgiHistoryValid) != 0u && weight > 0.0) {
            vec4 velocity = texelFetch(motionVectors, pixel, 0);
            vec4 signal;
            float trust;
            confidence = sampleHistory(pixel, velocity, guide, signal, trust);
            if (confidence > 0.0) {
                // A single ray cannot clamp a converged estimate of sky visibility.
                old = signal;
                age = round(trust);
                if (age < 12.0) weight = min(weight, age / (age + 1.0));
                float moving = smoothstep(4.0, 625.0, motionPixelsSquared(velocity));
                weight = min(weight, 1.0 - moving * 0.10);
            }
        }
        weight *= confidence;
        current.rgb *= rtgiImpulseScale(isolation, rtgiLuma(current.rgb), rtgiLuma(old.rgb), weight);
        resolved = mix(current, old, weight);
        // Restart a newly visible receiver at age one, including after a cut.
        float nextAge = 1.0 + round(confidence * age);
        if (nextAge < 12.0) resolved.a += 2.0 * nextAge;
        return;
    }
    if (rcDebugView() != 0) return;
    bool adaptive = adaptiveSampling();
    if (adaptive && !screenSky()) resolved.a = 0.0;
    if (guide.w <= 0.0 || (ssgi.flags & ssgiHistoryValid) == 0u) return;

    vec4 motion = texelFetch(motionVectors, pixel, 0);
    vec4 previousSignal;
    if (usesRc() && ssgi.viewAxes[1].w <= 0.0) return;
    float previousTrust;
    float confidence = sampleHistory(pixel, motion, guide, previousSignal, previousTrust);
    if (confidence <= 0.0) return;

    vec4 low = current;
    vec4 high = current;
    vec4 sum = current;
    vec4 sumSquares = current * current;
    float samples = 1.0;
    // Adjacent half pixels usually share the same probes. Bound the history
    // against neighboring probes so a single missed ray cannot erase it.
    int stride = usesRc() ? rcSpacing(0) / 2 : 1;
    for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
        if (x == 0 && y == 0) continue;
        ivec2 tap = clamp(halfPixel + ivec2(x, y) * stride, ivec2(0), size - 1);
        if (guideWeight(guide, surfaceGuide(ssgiFullPixel(tap))) < 0.25) continue;
        vec4 sampleValue = texelFetch(rawIndirect, tap, 0);
        low = min(low, sampleValue);
        high = max(high, sampleValue);
        if (usesRc()) {
            sum += sampleValue;
            sumSquares += sampleValue * sampleValue;
            samples += 1.0;
        }
    }
    vec4 previousValue = clamp(previousSignal, low, high);
    float speedSquared = motionPixelsSquared(motion);
    if (usesRc()) {
        // A single bright probe can give the entire neighborhood a large
        // min/max range. Limit moving history to the local distribution.
        vec4 mean = sum / samples;
        vec4 sigma = sqrt(max(sumSquares / samples - mean * mean, vec4(0.0)));
        vec4 upper = max(current, min(high, mean + 1.25 * sigma));
        vec3 lower = min(current.rgb, max(low.rgb, mean.rgb - 1.25 * sigma.rgb));
        vec3 delta = previousSignal.rgb - current.rgb;
        vec3 room = mix(current.rgb - lower, upper.rgb - current.rgb, greaterThan(delta, vec3(0.0)));
        // Clip along the segment from current to history. Independent channel
        // clamps can turn a moving colored bounce into a different hue.
        vec3 ratios = (room + 1e-5) / (abs(delta) + 1e-5);
        float retained = min(1.0, min(ratios.r, min(ratios.g, ratios.b)));
        vec3 clipped = current.rgb + delta * retained;

        // Alpha measures blocked solid angle. A disappearing hit can leave
        // the receiver's depth, normal and motion completely unchanged.
        float lostHits = smoothstep(0.08, 0.40, previousSignal.a - upper.a);
        float moving = smoothstep(ssgiStableSpeedSquared, 16.0, speedSquared);
        previousValue = mix(previousSignal, previousValue, mix(0.12, 1.0, moving));
        previousValue.rgb = mix(previousValue.rgb, clipped, max(moving, lostHits));
        confidence *= 1.0 - 0.9 * lostHits;
    } else {
        // Sparse rays can miss a small source for a whole neighborhood. Keep
        // some of the converged bounce on stationary, validated receivers.
        float clipRate = mix(0.40, 1.0, smoothstep(1.0, 16.0, speedSquared));
        previousValue.rgb = mix(previousSignal.rgb, previousValue.rgb, clipRate);
    }
    float stableWeight = usesRc() ? ssgi.viewAxes[1].w : 0.92;
    float weight = mix(stableWeight, min(stableWeight, 0.50), clamp(sqrt(speedSquared) / 20.0, 0.0, 1.0));
    resolved = mix(current, previousValue, weight * confidence);
    if (adaptive) {
        // Accumulate confidence over multiple stable, reprojected frames.
        // A large neighborhood clamp indicates changing illumination or newly
        // visible geometry and quickly restores the full trace budget.
        vec3 correction = abs(previousSignal.rgb - previousValue.rgb);
        bool agrees = all(lessThanEqual(correction, vec3(0.005) + high.rgb * 0.15));
        float trust = speedSquared <= ssgiStableSpeedSquared
            ? clamp(previousTrust + (agrees ? 0.25 : -0.5), 0.0, 1.0) : 0.0;
        resolved.a = screenSky() ? 2.0 * round(4.0 * trust) + clamp(resolved.a, 0.0, 1.0) : trust;
    }
}
