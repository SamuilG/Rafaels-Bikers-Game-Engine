#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_scalar_block_layout : require
#include "reflection_common.glsl"
layout(set=1,binding=6) uniform sampler2D albedo;
layout(set=1,binding=7) uniform sampler2D emissiveMetal;
layout(set=1,binding=10) uniform sampler2D rayHits;
layout(location=0) out vec4 correction;

struct Estimate { vec3 radiance; float distance; float coverage; };

float distanceCode(float packedValue) {
    return max(0.0, floor(packedValue * 0.25) - 1.0) / 510.0;
}

// Use the smaller change on each axis so one silhouette edge does not
// turn an otherwise smooth mirror into a rough receiver.
float normalChange(ivec2 p, vec3 n, ivec2 axis) {
    ivec2 edge = textureSize(normals, 0) - 1;
    vec3 a = texelFetch(normals, min(p + axis, edge), 0).xyz - n;
    vec3 b = texelFetch(normals, max(p - axis, ivec2(0)), 0).xyz - n;
    return min(dot(a,a), dot(b,b));
}

// Check independent trace samples before a single lamp hit spreads to
// multiple pixels. Two bright neighbors suffice to preserve a thin strip.
vec3 filteredRadiance(ivec2 cell, vec3 color, float roughness, ivec2 pixel, vec3 n) {
    const float floorPeak = 0.08;
    float peak = max(color.r, max(color.g, color.b));
    if (peak <= floorPeak || pc.mode.y != 0u) return color;

    const ivec2 offsets[8] = ivec2[](
        ivec2(-1,0), ivec2(1,0), ivec2(0,-1), ivec2(0,1),
        ivec2(-1,-1), ivec2(1,-1), ivec2(-1,1), ivec2(1,1));
    ivec2 extent = textureSize(rayHits, 0);
    float first = 0.0, second = 0.0;
    int count = 0;
    for (int i = 0; i < 8; ++i) {
        ivec2 q = cell + offsets[i];
        // Never duplicate an edge texel or treat a skipped ray as a miss.
        if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, extent))) continue;
        vec4 v = texelFetch(rayHits, q, 0);
        if (v.w < 0.0) continue;
        ++count;
        float p = max(v.r, max(v.g, v.b));
        second = max(second, min(first, p));
        first = max(first, p);
        if (peak <= floorPeak + 1.5 * second) return color;
    }
    if (count < 2) return color;

    // A glossy coat can still have rapidly varying normal-map slopes.
    // Only inspect those normals for unsupported highlights on smooth surfaces.
    float strength = smoothstep(0.1, 0.2, roughness);
    if (strength < 1.0) {
        float change = normalChange(pixel, n, ivec2(1,0)) + normalChange(pixel, n, ivec2(0,1));
        strength = max(strength, smoothstep(0.00001, 0.0004, change));
    }
    // Compress only the excess and keep the sample's chromaticity.
    float knee = floorPeak + 1.5 * second;
    float excess = peak - knee;
    float filtered = excess / (1.0 + strength * excess / knee);
    return color * ((knee + filtered) / peak);
}

Estimate gatherRay(ivec2 pixel, Receiver r, vec3 offset) {
    if (pc.trace.w == 1.0) {
        vec4 value = texelFetch(rayHits, pixel, 0);
        vec3 color = filteredRadiance(pixel, value.rgb, r.roughness, pixel, r.normal);
        return Estimate(color, distanceCode(value.w), value.w >= 4.0 ? 1.0 : 0.0);
    }
    // Sample the exact receiver chosen by the trace. Give the containing
    // cell nonzero weight for every pixel, even at odd viewport boundaries.
    vec2 q = (vec2(pixel) - 0.5) * 0.5;
    ivec2 lo = ivec2(floor(q));
    vec2 f = fract(q);
    float total = 0.0;
    float valid = 0.0;
    vec4 sum = vec4(0);
    float epsilon = max(0.015, length(offset) * 0.006);
    for (int i=0; i<4; ++i) {
        ivec2 c = ivec2(i & 1, i >> 1);
        ivec2 cell = clamp(lo + c, ivec2(0), textureSize(rayHits, 0) - 1);
        vec2 b = mix(1.0 - f, f, vec2(c));
        float w = b.x * b.y;
        if (w < 0.001) continue;
        vec4 value = texelFetch(rayHits, cell, 0);
        if (value.w < 0.0) continue;
        ivec2 otherPixel = receiverPixel(cell, int(value.w) & 3);
        vec3 n = texelFetch(normals, otherPixel, 0).xyz;
        w *= smoothstep(0.72, 0.99, dot(r.normal, n));
        vec3 other = receiverOffset(otherPixel, texelFetch(depthMap, otherPixel, 0).r);
        w *= 1.0 - smoothstep(epsilon, 3.0 * epsilon, abs(dot(r.normal, other - offset)));
        total += w;
        if (value.w >= 4.0) {
            valid += w;
            vec3 color = filteredRadiance(cell, value.rgb, r.roughness, otherPixel, n);
            sum += vec4(color, distanceCode(value.w)) * w;
        }
    }
    sum /= max(valid, 1e-5);
    return Estimate(sum.rgb, sum.w, valid / max(total, 0.05));
}

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    Receiver r;
    correction = vec4(0);
    if (pc.trace.z <= 0.0 && pc.mode.y == 0u) return;
    if (!readReceiver(pixel, r)) return;
    vec3 offset = receiverOffset(pixel, r.depth);
    vec4 screen = screenHit(pixel);
    Estimate ray = Estimate(vec3(0), 0.0, 0.0);
    if (screen.a < 0.999) ray = gatherRay(pixel, r, offset);
    float screenWeight = screen.a;
    float rayWeight = (1.0 - screenWeight) * ray.coverage;
    float coverage = screenWeight + rayWeight;
    if (pc.mode.y == 1u) {
        vec3 source = vec3(0.0,0.75,1.0)*screenWeight + vec3(1.0,0.32,0.015)*rayWeight;
        if (uScene.iblEnabled != 0u) source += vec3(0.02,0.08,0.8) * (1.0 - coverage);
        correction = vec4(source, 1.0);
        return;
    }
    if (pc.mode.y == 2u) {
        float d = ray.distance;
        correction = vec4(mix(vec3(1.0,0.8,0.15), vec3(0.03,0.1,0.75), d) * rayWeight, 1.0);
        return;
    }
    if (coverage <= 0.0 || pc.trace.z <= 0.0) return;

    vec4 base = texelFetch(albedo, pixel, 0);
    float metal = texelFetch(emissiveMetal, pixel, 0).a;
    vec3 V = normalize(-offset);
    vec3 response;
    if (r.material.r < 0.0) {
        response = pbrUnpackRgb4(metal);
        response *= response;
    } else {
        vec4 fresnel = pbrFresnelTerms(base.rgb, metal, pbrUnpackDielectric(r.material.gba));
        vec2 dfg = textureLod(uBrdfLut, vec2(clamp(dot(r.normal,V),0.0001,1.0), r.roughness), 0.0).rg;
        response = pbrSpecularIblResponse(fresnel, dfg, pbrEnergyCompensation(fresnel.rgb,dfg));
        response *= r.material.r;
    }
    // Both paths replace exactly one copy of the receiver's environment term.
    // A miss leaves the original GGX IBL untouched, even at strength > 1.
    vec3 incoming = screen.rgb * screenWeight + ray.radiance * rayWeight;
    vec3 environment = vec3(0);
    if (uScene.iblEnabled != 0u)
        environment = pbrSampleSpecularEnvironment(reflect(-V,r.normal), r.roughness)
            * max(uScene.iblParams.z,0.0) * max(uScene.iblParams.x,0.0);
    float fade = 1.0 - smoothstep(0.5 * pc.trace.x, pc.trace.x, r.roughness);
    float replace = min(1.0,pc.trace.z) * coverage;
    vec3 delta = (pc.trace.z * incoming - environment * replace) * response * (fade * base.a);
    correction = vec4(clamp(delta,-65504.0,65504.0), fade * replace);
}
