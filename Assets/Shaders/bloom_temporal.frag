#version 450

layout(set = 0, binding = 0) uniform sampler2D currentBloom;
layout(set = 0, binding = 1) uniform sampler2D previousBloom;
layout(set = 0, binding = 2) uniform sampler2D sceneDepth;
layout(set = 0, binding = 3) uniform sampler2D sceneMotion;
layout(set = 0, binding = 4) uniform sampler2D sceneMetadata;
layout(push_constant) uniform BloomTemporal {
    vec2 currentJitterPixels;
    vec2 previousJitterPixels;
    float nearPlane;
    float farPlane;
    uint historyValid;
    float bloomThreshold;
} pc;
layout(location = 0) out vec4 resolved;

const float kSkyDepth = -1.0;
const float kUntrackableDepth = -2.0;
const float kFarEdgeDepth = 16.0;

float peak(vec3 color) {
    return max(color.r, max(color.g, color.b));
}

float linearDepth(float depth) {
    if (depth >= 1.0) return kSkyDepth;
    return min(pc.nearPlane / (1.0 - depth + depth * pc.nearPlane / pc.farPlane), 65504.0);
}

vec2 bloomTexel(vec2 rasterPosition, ivec2 rasterSize, ivec2 bloomSize) {
    vec2 last = vec2(bloomSize - 1);
    vec2 beforeLastCenter = 2.0 * last - 1.0;
    vec2 lastCenter = min(2.0 * last + 1.0, vec2(rasterSize) - 0.5);
    // The prefilter's last 2x2 block can contain only one pixel along an odd axis.
    vec2 interior = 0.5 * rasterPosition - 0.5;
    vec2 edge = last - 1.0 + (rasterPosition - beforeLastCenter) / (lastCenter - beforeLastCenter);
    return clamp(mix(interior, edge, greaterThan(rasterPosition, beforeLastCenter)), vec2(0), last);
}

// A distant bulb can cover a single depth sample on one jitter phase and
// none on the next. Mark such stationary edges with the sign of their
// linear depth. Keep the sky and invalid-history sentinels distinct.
float depthAgreement(float current, float previous, bool stationary) {
    bool edge = current <= -kFarEdgeDepth || previous <= -kFarEdgeDepth;
    if (current <= -kFarEdgeDepth) current = -current;
    if (previous <= -kFarEdgeDepth) previous = -previous;
    if (stationary && edge && (current >= kFarEdgeDepth || current == kSkyDepth)
        && (previous >= kFarEdgeDepth || previous == kSkyDepth)) return 1.0;
    if (current == kSkyDepth) return previous == kSkyDepth ? 1.0 : 0.0;
    if (previous <= 0.0) return 0.0;
    float tolerance = max(0.02, 0.02 * current);
    return 1.0 - smoothstep(tolerance, 3.0 * tolerance, abs(current - previous));
}

vec4 sampleHistory(vec2 texel, ivec2 bloomSize, float depth, bool stationary) {
    ivec2 origin = ivec2(floor(texel));
    vec2 fraction = fract(texel);
    vec3 colorSum = vec3(0);
    float weightSum = 0.0;
    // Reject each tap separately so a bilinear lookup cannot blend two surfaces.
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            ivec2 pixel = min(origin + ivec2(x, y), bloomSize - 1);
            vec4 history = texelFetch(previousBloom, pixel, 0);
            vec2 weight = mix(1.0 - fraction, fraction, vec2(x, y));
            float agreement = weight.x * weight.y * depthAgreement(depth, history.a, stationary);
            colorSum += history.rgb * agreement;
            weightSum += agreement;
        }
    }
    return vec4(colorSum / max(weightSum, 0.0001), weightSum);
}

void main() {
    ivec2 rasterSize = textureSize(sceneDepth, 0);
    ivec2 bloomSize = textureSize(currentBloom, 0);
    vec2 stableCenter = min(2.0 * vec2(ivec2(gl_FragCoord.xy)) + 1.0, vec2(rasterSize) - 0.5);
    vec2 rasterCenter = stableCenter + pc.currentJitterPixels;
    vec2 currentTexel = bloomTexel(rasterCenter, rasterSize, bloomSize);
    vec3 current = textureLod(currentBloom, (currentTexel + 0.5) / vec2(bloomSize), 0).rgb;

    // Center a 3x3 search on the jittered sample. A thin light can move
    // just outside the 2x2 prefilter block while still contributing to it.
    ivec2 centerPixel = clamp(ivec2(rasterCenter), ivec2(0), rasterSize - 1);
    ivec2 motionPixel = centerPixel;
    float closest = texelFetch(sceneDepth, centerPixel, 0).r;
    float farthest = closest;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) continue;
            ivec2 pixel = clamp(centerPixel + ivec2(x, y), ivec2(0), rasterSize - 1);
            float depth = texelFetch(sceneDepth, pixel, 0).r;
            farthest = max(farthest, depth);
            if (depth < closest) {
                closest = depth;
                motionPixel = pixel;
            }
        }
    }

    // Track the closest surface and let sampleHistory reject mismatched taps.
    vec2 blockUv = (floor(rasterCenter - 0.5) + 1.0) / vec2(rasterSize);
    bool portal = any(greaterThan(textureGather(sceneMetadata, blockUv, 3), vec4(1.5)));
    vec2 motion = texelFetch(sceneMotion, motionPixel, 0).xy;
    vec2 centerMotion = texelFetch(sceneMotion, centerPixel, 0).xy;
    // A foreground object moving independently cannot carry the background glow.
    bool trackable = !portal && distance(motion, centerMotion) <= 1.0;
    vec2 jitterMotion = pc.previousJitterPixels - pc.currentJitterPixels;
    motion -= jitterMotion;
    bool stationary = max(length(motion), length(centerMotion - jitterMotion)) < 0.08;
    float depth = linearDepth(closest);
    bool edge = stationary && depth >= kFarEdgeDepth && (farthest >= 1.0 || linearDepth(farthest) > 1.02 * depth);
    float historyDepth = edge ? -depth : depth;
    resolved = vec4(current, trackable ? historyDepth : kUntrackableDepth);
    if (pc.historyValid == 0u || !trackable) return;

    vec2 previousCenter = stableCenter + motion;
    if (any(isnan(motion)) || any(isinf(motion)) || any(lessThan(previousCenter, vec2(0.5))) ||
        any(greaterThan(previousCenter, vec2(rasterSize) - 0.5))) return;
    vec4 history = sampleHistory(bloomTexel(previousCenter, rasterSize, bloomSize), bloomSize, historyDepth, stationary);
    if (history.a < 0.0001) return;

    ivec2 center = ivec2(round(currentTexel));
    float localPeak = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            ivec2 pixel = clamp(center + ivec2(x, y), ivec2(0), bloomSize - 1);
            localPeak = max(localPeak, peak(texelFetch(currentBloom, pixel, 0).rgb));
        }
    }

    float moving = smoothstep(0.25, 12.0, length(motion));
    // Faint glints can fall below the threshold for an entire jitter phase.
    // Allow low-energy tails while clipping unsupported bright history without changing its hue.
    float allowedPeak = 1.25 * localPeak + mix(0.20, 0.03, moving) * pc.bloomThreshold;
    history.rgb *= min(1.0, allowedPeak / max(peak(history.rgb), 0.0001));
    float stillWeight = stationary ? mix(0.88, 0.95, smoothstep(kFarEdgeDepth, 32.0, depth)) : 0.88;
    float weight = mix(stillWeight, 0.40, moving) * history.a;
    resolved.rgb = mix(current, history.rgb, weight);
}
