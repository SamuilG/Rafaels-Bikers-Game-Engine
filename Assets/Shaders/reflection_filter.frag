#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_samplerless_texture_functions : require
#include "reflection_common.glsl"
#include "reflection_sample.glsl"

#include "reflection_reprojection.glsl"

// Accumulate premultiplied hit radiance and coverage as separate quantities.
// Otherwise missing the scene would darken a rough surface, and a valid
// black hit could become a hole through which the sky is visible.
vec4 estimate(ivec2 cell, SampleGeometry s, vec3 offset, float gloss,
              out vec4 lower, out vec4 upper) {
    vec4 center = texelFetch(rawHits, cell, 0);
    float total = center.a;
    center.a = s.range > 0u ? 1.0 : 0.0;
    lower = upper = center;
    float spatial = pc.filterParams.y;
    bool needBounds = (pc.mode.z & 2u) != 0u;
    if (!needBounds && spatial <= 0.0) return center;
    vec4 sum = vec4(0);
    float weights = 0.0;
    float first = peak(center.rgb), second = 0.0;
    vec3 brightest = center.rgb;
    float brightestWeight = -1.0;
    float sigma = max(0.012, s.z * 0.004);
    float edge = mix(0.992, 0.90, gloss * smoothstep(0.1, 0.45, s.rough));
    float radius = mix(0.35, 1.0, smoothstep(0.08, 0.33, s.rough));
    const ivec2 neighbors[8] = ivec2[](ivec2(0,-1), ivec2(1,0), ivec2(0,1), ivec2(-1,0),
        ivec2(-1,-1), ivec2(-1,1), ivec2(1,-1), ivec2(1,1));
    for (int i = 0; i < 8; ++i) {
        ivec2 q = cell + neighbors[i];
        if (!inside(q)) continue;
        SampleGeometry b = unpackGeometry(texelFetch(rawInfo, q, 0).xy);
        if (b.z == 0.0 || abs(s.rough - b.rough) > 0.085) continue;
        float w = smoothstep(edge, 0.9997, dot(b.n, s.n));
        float dz = abs(dot(sampleOffset(q, b) - offset, s.n));
        w *= 1.0 - smoothstep(sigma, sigma * 3.0, dz);
        if (w < 0.01) continue;
        vec4 c = texelFetch(rawHits, q, 0);
        w *= c.a * (i < 4 ? radius : 0.68 * radius * radius);
        if (w <= 0.0) continue;
        c.a = b.range > 0u ? 1.0 : 0.0;
        float p = peak(c.rgb);
        second = max(second, min(p, first));
        if (p > first) {
            first = p;
            brightest = c.rgb;
            brightestWeight = w;
        }
        lower = min(lower, c);
        upper = max(upper, c);
        sum += w * c;
        weights += w;
    }
    // Keep exact mirrors crisp. Compress only isolated spikes in a rough
    // lobe, without cutting the supported highlights of extended lights.
    if (weights > 0.5 && spatial > 0.0 && first > 0.08) {
        float knee = 0.08 + 2.0 * second;
        float excess = max(0.0, first - knee);
        float reduction = spatial * smoothstep(0.09, 0.22, s.rough);
        float trim = (excess - excess / (1.0 + reduction * excess / knee)) / first;
        // Account for the outlier once, including when it is a neighbor
        // that would otherwise feed eight unrelated cells at full energy.
        if (brightestWeight < 0.0) center.rgb *= 1.0 - trim;
        else sum.rgb = max(sum.rgb - brightest * (brightestWeight * trim), vec3(0));
    }
    float w = spatial * gloss;
    return (center * total + sum * w) / max(1e-5, total + weights * w);
}

void main() {
    ivec2 cell = ivec2(gl_FragCoord.xy);
    info = texelFetch(rawInfo, cell, 0).xy;
    filtered = vec4(0);
    if (info.x == 0u) return;
    SampleGeometry s = unpackGeometry(info);
    vec3 offset = sampleOffset(cell, s);
    float gloss = glossyAmount(s.rough);
    vec4 lower, upper;
    filtered = estimate(cell, s, offset, gloss, lower, upper);
    vec4 history;
    float age, travel;
    uint unusedKey;
    if (reproject(cell, s, offset, gloss, history, age, travel, unusedKey) &&
        // If a whole neighborhood has cleared, even a small positive
        // radiance floor produces a visible ghost in the tone-mapped dark.
        !(upper.a == 0.0 && history.a > 0.1)) {
        // Limit stale highlights on newly uncovered surfaces. Let broad
        // noisy lobes retain a small amount of sub-sample variation.
        vec4 margin = (upper - lower) * mix(0.05, 0.22, gloss);
        margin += min(upper, vec4(vec3(0.002 + 0.006 * gloss), 0.05 * gloss));
        history = clamp(history, lower - margin, upper + margin);
        float motion = length(pc.eyeDelta.xyz) / max(s.z, 0.05);
        age = min(age, mix(pc.filterParams.z, 2.0, smoothstep(0.02, 0.18, motion)));
        if (abs(history.a - filtered.a) > 0.65) age = min(age, 2.0);
        filtered = mix(filtered, history, age / (1.0 + age));
    } else age = 0.0;
    info.y |= uint(round(age + 1.0)) << 26u;
    filtered = clamp(filtered, vec4(0.0), vec4(65504.0,65504.0,65504.0,1.0));
}
