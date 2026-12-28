#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_scalar_block_layout : require
#define REFLECTION_QUALITY
#include "reflection_common.glsl"
#include "reflection_sample.glsl"
layout(set=1,binding=6) uniform sampler2D albedo;
layout(set=1,binding=7) uniform sampler2D emissiveMetal;
layout(set=1,binding=10) uniform sampler2D rawHits;
layout(set=1,binding=14) uniform sampler2D rayColors;
layout(set=1,binding=15) uniform usampler2D geometry;
layout(location=0) out vec4 correction;

struct Estimate { vec3 radiance; float distance; float coverage; };

vec4 resolvedColor(ivec2 cell) {
    return (pc.mode.z & 16u) != 0u ? texelFetch(rawHits, cell, 0) : texelFetch(rayColors, cell, 0);
}

vec4 diagnostic(ivec2 pixel) {
    ivec2 cell = pixel / int(pc.trace.w);
    SampleGeometry s = unpackGeometry(texelFetch(geometry, cell, 0).xy);
    if (s.z == 0.0 || screenHit(pixel).a >= 0.999) return vec4(0);
    if (pc.mode.y == 3u) return vec4(texelFetch(rawHits, cell, 0).rgb, 1.0);
    if (pc.mode.y == 4u) return vec4(resolvedColor(cell).rgb, 1.0);
    if (pc.mode.y == 5u) return vec4(vec3(float(s.age) / pc.filterParams.z), 1.0);
    if (pc.mode.y == 8u) {
        if (!skinHit(s)) return vec4(0,0,0,1);
        uint speed = skinSpeed(s);
        return vec4(speed == 0u ? vec3(0,1,0) : speed == 1u ? vec3(1,1,0) :
            speed == 2u ? vec3(1,.35,0) : vec3(1,0,0), 1);
    }
    return s.age > 1u ? vec4(.02, .65, .06, 1) : vec4(1, .025, .005, 1);
}

Estimate gatherRay(ivec2 pixel, Receiver r, vec3 offset, float screenWeight, out float screenMix) {
    screenMix = 0.0;
    if (pc.trace.w == 1.0) {
        vec4 value = resolvedColor(pixel);
        float d = hitFraction((texelFetch(geometry, pixel, 0).y >> 2u) & 511u);
        screenMix = screenWeight * screenHistoryShare(float(guideRoughnessCode(r.roughness)) / 63.0);
        return Estimate(value.rgb / max(value.a, 1e-5), d, value.a);
    }
    // A joint bilateral reconstruction reads metadata once per tap. The
    // filter was evaluated once per trace cell, not four times per pixel.
    vec2 grid = (vec2(pixel) - 0.5) * 0.5;
    ivec2 lo = ivec2(floor(grid));
    vec2 f = fract(grid);
    float total = 0.0, distanceSum = 0.0;
    vec4 sum = vec4(0);
    float sigma = max(0.015, length(offset) * 0.006);
    for (int i = 0; i < 4; ++i) {
        ivec2 c = ivec2(i & 1, i >> 1);
        ivec2 cell = clamp(lo + c, ivec2(0), textureSize(geometry, 0) - 1);
        SampleGeometry s = unpackGeometry(texelFetch(geometry, cell, 0).xy);
        if (s.z == 0.0) continue;
        vec2 factors = mix(1.0 - f, f, vec2(c));
        float w = factors.x * factors.y;
        w *= smoothstep(0.80, 0.998, dot(r.normal, s.n));
        w *= 1.0 - smoothstep(0.045, 0.16, abs(r.roughness - s.rough));
        w *= 1.0 - smoothstep(sigma, 3.0 * sigma, abs(dot(r.normal, sampleOffset(cell, s) - offset)));
        vec4 value = resolvedColor(cell);
        // A 2x2 cell may trace a different corner than the pixel being
        // reconstructed. Only debit SSR contributed by the accepted taps.
        if (screenWeight > 0.0 && (pc.mode.z & 0xff00u) != 0u) {
            float share = screenHistoryShare(s.rough);
            if (share > 0.0) screenMix += w * share * screenHit(receiverPixel(cell, int(s.corner))).a;
        }
        total += w;
        sum += w * value;
        distanceSum += w * value.a * hitFraction(s.range);
    }
    screenMix /= max(total, 0.05);
    return Estimate(sum.rgb / max(sum.a, 1e-5), distanceSum / max(sum.a, 1e-5), sum.a / max(total, 0.05));
}

#include "reflection_output.glsl"
