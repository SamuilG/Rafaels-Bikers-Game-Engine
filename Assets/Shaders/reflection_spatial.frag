#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_scalar_block_layout : require
#include "reflection_common.glsl"
#include "reflection_sample.glsl"
layout(set=1,binding=14) uniform sampler2D rayColors;
layout(set=1,binding=15) uniform usampler2D geometry;
layout(location=0) out vec4 result;

// Second scale of a separable [1,2,1] kernel with holes. The temporal
// history stays at the first scale, so blur never builds up over time.
void main() {
    ivec2 cell = ivec2(gl_FragCoord.xy);
    vec4 center = texelFetch(rayColors, cell, 0);
    result = center;
    SampleGeometry s = unpackGeometry(texelFetch(geometry, cell, 0).xy);
    float amount = glossyAmount(s.rough) * smoothstep(0.08, 0.21, s.rough) * pc.filterParams.y;
    if (s.z == 0.0 || amount <= 0.0) return;
    vec3 offset = sampleOffset(cell, s);
    float sigma = max(0.008, s.z * 0.003);
    float minCos = mix(.996, .94, smoothstep(.1, .42, s.rough));
    vec4 sum = center * 4.0;
    float weights = 4.0;
    for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
        if (x == 0 && y == 0) continue;
        ivec2 q = cell + ivec2(x, y) * 2;
        if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, textureSize(rayColors, 0)))) continue;
        SampleGeometry b = unpackGeometry(texelFetch(geometry, q, 0).xy);
        if (b.z <= 0.0 || abs(b.rough - s.rough) > .055) continue;
        float w = (x == 0 || y == 0) ? 2.0 : 1.0;
        w *= smoothstep(minCos, .9998, dot(s.n, b.n));
        w *= 1.0 - smoothstep(sigma, sigma * 3.0, abs(dot(sampleOffset(q, b) - offset, s.n)));
        vec4 tap = texelFetch(rayColors, q, 0);
        // Do not wash an environment opening across an occluder.
        w *= 1.0 - smoothstep(.25, .92, abs(tap.a - center.a));
        weights += w;
        sum += tap * w;
    }
    result = mix(center, sum / weights, amount);
}
