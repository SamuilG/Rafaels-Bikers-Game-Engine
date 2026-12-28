#version 450
#extension GL_GOOGLE_include_directive : require
#include "ssgi_common.glsl"

layout(set=0, binding=3) uniform sampler2D oldMoments;
layout(set=0, binding=4) uniform sampler2D rawIndirect;
layout(set=0, binding=5) uniform sampler2D motionVectors;
layout(set=0, binding=6) uniform sampler2D oldLight;
layout(set=0, binding=7) uniform sampler2D oldGuide;

layout(location=0) out vec4 resolved; // incoming radiance and open sky fraction
layout(location=1) out vec4 guide;    // world normal and linear depth
layout(location=2) out vec4 moments;  // E[L], E[L^2], history age, work + character response

// Interpolate moments with exactly the same footprint as the irradiance.
// Clamp the footprint, not individual channels of the reprojected light.
// A single frame of binary visibility cannot bound a converged estimate.
float reproject(ivec2 pixel, vec4 motion, out vec4 light, out vec4 stats) {
    light = stats = vec4(0);
    if ((ssgi.flags & ssgiHistoryValid) == 0u || !(motion.w >= 0.5 && motion.z > 0.0)) return 0.0;
    vec2 size = vec2(ssgiSize());
    vec2 p = vec2(pixel) + motion.xy * size;
    if (!all(greaterThanEqual(p, vec2(-0.5))) || !all(lessThan(p, size - 0.5))) return 0.0;
    vec2 grid = ssgiHalfGrid(p);
    vec2 f = fract(grid);
    float support = 0.0;
    for (int y=0; y<=1; ++y) for (int x=0; x<=1; ++x) {
        vec2 blend = mix(1.0 - f, f, vec2(x,y));
        float w = blend.x * blend.y;
        if (w <= 0.0) continue;
        ivec2 tap = ivec2(grid) + ivec2(x,y);
        vec4 g = texelFetch(oldGuide, tap, 0);
        if (g.w <= 0.0 || dot(guide.xyz, g.xyz) < 0.76 ||
            abs(motion.z - g.w) > max(0.035, motion.z * 0.025)) continue;
        vec4 m = texelFetch(oldMoments, tap, 0);
        if (m.z < 1.0) continue;
        m.w = mod(abs(m.w), 2.0);
        stats += w * m;
        light += w * texelFetch(oldLight, tap, 0);
        support += w;
    }
    float inv = 1.0 / max(support, 1e-5);
    stats *= inv;
    light *= inv;
    return smoothstep(0.0, 0.35, support);
}

void accumulate() {
    ivec2 cell = ivec2(gl_FragCoord.xy);
    ivec2 pixel = ssgiFullPixel(cell);
    guide = surfaceGuide(pixel);
    moments = vec4(0);
    resolved = vec4(0);
    if (guide.w <= 0.0) return;
    vec4 motion = texelFetch(motionVectors, pixel, 0);
    vec4 old, stats;
    float confidence = reproject(pixel, motion, old, stats);

    // A missing sample is never a miss into the sky. On a validated,
    // quiet surface retain the actual irradiance and moments unchanged.
    vec4 center = texelFetch(rawIndirect, cell, 0);
    if (center.a < 0.0 && confidence >= 0.999) {
        resolved = old;
        moments = vec4(stats.xyz, stats.w * 0.75);
        return;
    }

    vec4 sum = vec4(0.0);
    float second = 0.0, total = 0.0, character = 0.0;
    ivec2 extent = textureSize(rawIndirect, 0);
    for (int y=-1; y<=1; ++y) for (int x=-1; x<=1; ++x) {
        ivec2 tap = cell + ivec2(x,y);
        if (any(lessThan(tap, ivec2(0))) || any(greaterThanEqual(tap, extent))) continue;
        bool same = x == 0 && y == 0;
        vec4 s = same ? center : texelFetch(rawIndirect, tap, 0);
        if (s.a < 0.0) continue;
        float w = 1.0;
        if (!same) {
            vec4 g = surfaceGuide(ssgiFullPixel(tap));
            float dz = abs(guide.w - g.w) / max(guide.w, 0.5);
            w = (1.0 - smoothstep(0.01, 0.04, dz)) * smoothstep(0.55, 0.92, dot(guide.xyz, g.xyz));
            w *= (x*y == 0) ? 0.9 : 0.72;
        }
        float l = rtgiLuma(s.rgb);
        second += w * l * l;
        if (mod(s.a, 4.0) >= 2.0) character += w;
        // Store the open fraction directly. Repeated FP16 writes of a
        // nearly-one blocked fraction erode dark corners under reprojection.
        s.a = 1.0 - mod(s.a, 2.0);
        sum += w * s;
        total += w;
    }
    if (total <= 0.0) {
        resolved = confidence > 0.0 ? old : vec4(0);
        moments = vec4(stats.xyz, 0.0);
        return;
    }
    vec4 current = sum / total;
    float m2 = second / total;
    float age = min(stats.z, 48.0);
    float base = ssgi.viewAxes[1].w;
    float speed2 = confidence > 0.0 ? motionPixelsSquared(motion) : 0.0;
    float stationary = (1.0 - smoothstep(3.0, 196.0, speed2)) * ssgi.viewAxes[1].x;
    // A small extension on stable receivers. Zero history remains zero
    // and the first frames use a running mean instead of a long tail.
    float extension = min(0.036, min(0.2 * base, 0.6 * (1.0 - base)));
    float weight = min(min(0.98, base + extension * stationary), age / (age + 1.0));
    weight = min(weight, 1.0 - 0.07 * smoothstep(4.0, 625.0, speed2));
    float heat = max(character / total, stats.w * 0.75);
    // A stationary wall's motion vector cannot describe the moving rider
    // in front of a lamp. Shorten history locally, including after departure.
    weight *= 1.0 - ssgi.viewAxes[1].z * smoothstep(0.035, 0.65, heat) * 0.55;
    // A coherent lighting step on a low-variance surface should respond
    // faster. Keep the Monte Carlo tail on sparsely lit receivers.
    float l = rtgiLuma(current.rgb);
    float sigma = sqrt(rtgiVariance(stats.xy) + max(0.0, m2 - l*l));
    float change = abs(l - stats.x) / (0.01 + sigma);
    float stepResponse = smoothstep(1.5, 4.0, change) * smoothstep(2.0, 5.0, total) * ssgi.viewAxes[1].x;
    weight *= confidence * (1.0 - stepResponse * 0.48);
    resolved = mix(current, old, weight);
    moments.xy = vec2(rtgiLuma(resolved.rgb), mix(m2, stats.y, weight));
    moments.z = min(48.0, 1.0 + confidence * age * (1.0 - stepResponse));
    // Preserve work flags separately from the continuous history data.
    moments.w = (center.a < 0.0 ? 0.0 : center.a >= 4.0 ? 6.0 : 2.0) + heat;
    if (center.a >= 0.0 && mod(center.a, 4.0) >= 2.0) moments.w = -moments.w;
}

// Some render targets truncate on write. A small one-sided error compounds
// over a long history, especially on dim walls. Explicitly round the bounded,
// nonnegative signal and its moments to the nearest representable half.
vec4 historyFP16(vec4 v) {
    uvec4 bits = floatBitsToUint(v);
    uvec4 rounded = (bits + 4095u + ((bits >> 13u) & 1u)) & 0xffffe000u;
    // The spacing below the smallest normal half is constant (2^-24).
    vec4 subnormal = roundEven(v * 16777216.0) * (1.0 / 16777216.0);
    return mix(subnormal, uintBitsToFloat(rounded), greaterThanEqual(v, vec4(1.0 / 16384.0)));
}

void main() {
    accumulate();
    resolved = historyFP16(resolved);
    moments.xy = historyFP16(vec4(moments.xy, 0, 0)).xy;
}
