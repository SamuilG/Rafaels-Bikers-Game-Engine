#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_samplerless_texture_functions : require
#include "reflection_common.glsl"
#include "reflection_sample.glsl"

layout(set=1,binding=10) uniform sampler2D rawHits;
layout(set=1,binding=11) uniform usampler2D rawInfo;
layout(set=1,binding=12) uniform sampler2D previousColor;
layout(set=1,binding=13) uniform usampler2D previousInfo;
layout(set=1,binding=16) uniform texture2D velocity;
layout(location=0) out vec4 filtered;
layout(location=1) out uvec2 info;

float peak(vec3 v) { return max(v.r, max(v.g, v.b)); }

bool inside(ivec2 q) {
    return all(greaterThanEqual(q, ivec2(0))) && all(lessThan(q, textureSize(rawHits, 0)));
}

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

// A reflection from a plane moves like a virtual point behind the plane.
// Reproject that point, then intersect the previous view ray with the
// receiver plane to predict *both* depths. Rough lobes have no single
// virtual point, so anchor them progressively closer to the receiver.
bool reproject(ivec2 cell, SampleGeometry s, vec3 offset, float gloss,
               out vec4 history, out float age) {
    if ((pc.mode.z & 2u) == 0u) return false;
    uint speed = skinSpeed(s);
    if (speed == 3u) return false;
    mat4 prevVP = pc.transform;
    vec3 prevForward = vec3(prevVP[0].w, prevVP[1].w, prevVP[2].w);
    if (dot(prevForward, -transpose(mat3(uScene.camera))[2]) < 0.8 ||
        dot(pc.eyeDelta.xyz, pc.eyeDelta.xyz) > 25.0) return false;
    float lengthToHit = hitLength(s.range);
    vec3 virtualPoint = offset + normalize(offset) * (lengthToHit * (1.0 - gloss));
    vec3 fromPrev = virtualPoint - pc.eyeDelta.xyz;
    float projectedDepth = dot(prevForward, fromPrev);
    float denom = dot(fromPrev, s.n);
    if (projectedDepth <= 0.001 || abs(denom) < 1e-6) return false;
    float plane = dot(offset - pc.eyeDelta.xyz, s.n) / denom;
    float z = plane * projectedDepth;
    if (z <= 0.001 || plane > 1.01) return false;
    vec2 prevNdc = (prevVP * vec4(fromPrev, 0.0)).xy / projectedDepth;
    if (any(greaterThan(abs(prevNdc), vec2(1.0)))) return false;
    vec2 size = vec2(textureSize(depthMap, 0));
    vec2 pixels = (prevNdc * 0.5 + 0.5) * size - 0.5;
    float receiverMotion = 0.0;
    if ((pc.mode.z & 32u) != 0u) {
        // The motion buffer includes camera motion and jitter. Add only
        // the object's residual to the virtual-point reprojection.
        ivec2 receiver = receiverPixel(cell, int(s.corner));
        vec4 mv = texelFetch(velocity, receiver, 0);
        vec4 prevReceiver = prevVP * vec4(offset - pc.eyeDelta.xyz, 0.0);
        if (mv.w < 0.5 || mv.z <= 0.0 || prevReceiver.w <= 0.0) return false;
        vec2 projected = (prevReceiver.xy / prevReceiver.w * 0.5 + 0.5) * size - 0.5;
        vec2 residual = vec2(receiver) + mv.xy * size - projected;
        receiverMotion = length(residual);
        if (receiverMotion > 32.0) return false;
        if (receiverMotion > 0.2) pixels += residual;
        z += mv.z - prevReceiver.w;
    }
    vec2 corner = vec2(receiverPixel(ivec2(0), int(s.corner)));
    ivec2 base = ivec2(floor((pixels - corner) / pc.trace.w));
    float expectedHit = (1.0 - plane) * length(fromPrev);
    float sum = 0.0;
    history = vec4(0);
    age = 0.0;
    for (int i = 0; i < 4; ++i) {
        ivec2 q = base + ivec2(i & 1, i >> 1);
        if (!inside(q)) continue;
        SampleGeometry b = unpackGeometry(texelFetch(previousInfo, q, 0).xy);
        if (b.age == 0u || b.z <= 0.0 || abs(b.z - z) > max(0.022, z * 0.025) ||
            abs(b.rough - s.rough) > 0.055 || dot(b.n, s.n) < mix(0.992, 0.945, gloss)) continue;
        // For a rough lobe, a change of hit is expected. Still reject a
        // fast limb that has just vacated a stationary reflector.
        if (skinSpeed(b) >= 2u && !skinHit(s)) continue;
        // Stochastic rays legitimately see different objects each frame.
        // A deterministic mirror must agree on the hit and its distance.
        if (gloss < 0.25) {
            if ((s.range == 0u) != (b.range == 0u) || s.key != b.key) continue;
            float error = abs(hitLength(b.range) - mix(expectedHit, lengthToHit, gloss));
            if (error > max(0.045, 0.09 * lengthToHit + 0.01 * s.z) + gloss * lengthToHit) continue;
        }
        vec2 delta = abs(pixels - vec2(receiverPixel(q, int(b.corner)))) / pc.trace.w;
        vec2 factors = max(vec2(0.0), 1.0 - delta);
        float w = factors.x * factors.y;
        vec4 old = texelFetch(previousColor, q, 0);
        history += old * w;
        age += min(float(b.age), skinSpeed(b) != 0u ? 2.0 : 32.0) * w;
        sum += w;
    }
    if (sum < 0.2) return false;
    history /= sum;
    age = min(age / sum, pc.filterParams.z - 1.0);
    if (speed != 0u) age = min(age, speed == 1u ? 2.0 : 0.5);
    age = mix(age, min(age, 2.0), smoothstep(1.0, 8.0, receiverMotion));
    // Repeated fractional bilinear shifts diffuse fine mirror details even
    // with perfect motion. Limit feedback by the width of that interpolation
    // kernel. Integer shifts and the stochastic GGX lobe keep their history.
    vec2 f = fract((pixels - corner) / pc.trace.w);
    vec2 variance = f * (1.0 - f);
    float blur = 4.0 * max(variance.x, variance.y) * (1.0 - gloss);
    age = min(age, 0.75 / max(0.01, blur));
    return true;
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
    float age;
    if (reproject(cell, s, offset, gloss, history, age) &&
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
