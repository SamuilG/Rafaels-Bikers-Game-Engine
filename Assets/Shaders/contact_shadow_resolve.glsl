// Only the contact-enabled deferred variants declare this binding.
#include "reflection_view.glsl"
layout(set=2, binding=1) uniform sampler2D contactMask;

float contactOcclusion(ivec2 pixel, vec3 N, float depth) {
    ivec2 size = textureSize(gDepth,0);
    ivec2 cells = textureSize(contactMask,0);
    if (cells == size) return texelFetch(contactMask,pixel,0).r;

    // Half-resolution rays are centered on the odd pixel in each 2x2 quad.
    // Reject other depth layers and discontinuous normals during upsampling.
    vec2 coord = (vec2(pixel) - 1.0) * 0.5;
    ivec2 base = ivec2(floor(coord));
    // One gather covers TL, TR, BL, BR after the swizzle. Most quads have
    // no blockers, so avoid reconstructing any positions or normals there.
    vec4 hits = textureGather(contactMask, (vec2(base) + 1.0) / vec2(cells), 0).wzxy;
    if (all(equal(hits, vec4(0.0)))) return 0.0;
    vec2 f = fract(coord);
    if (f == vec2(0.0)) return hits.x;
    vec3 center = reflectionViewPosition((vec2(pixel) + 0.5) / vec2(size), depth);
    vec3 nView = mat3(uScene.camera) * N;
    float footprint = 2.0 * abs(center.z) / (float(size.y) * abs(uScene.projection[1][1]));
    float total = 0.0, sum = 0.0;
    for (int i=0; i<4; ++i) {
        ivec2 corner = ivec2(i & 1, i >> 1);
        vec2 weights = mix(1.0 - f, f, vec2(corner));
        float w = weights.x * weights.y;
        if (w <= 0.0) continue;
        ivec2 cell = clamp(base + corner, ivec2(0), cells - 1);
        ivec2 q = min(2 * cell + 1, size - 1);
        vec3 other = texelFetch(gNormal,q,0).xyz;
        float agree = dot(N, other);
        if (agree <= 0.5) continue;
        float z = texelFetch(gDepth,q,0).r;
        vec3 delta = reflectionViewPosition((vec2(q) + 0.5) / vec2(size), z) - center;
        float separation = max(abs(dot(delta,nView)), 0.1 * abs(delta.z));
        w *= smoothstep(0.5,0.9,agree) * (1.0 - smoothstep(0.35,1.35,separation / max(footprint,1e-6)));
        sum += w * hits[i];
        total += w;
    }
    return sum / max(total,0.12);
}
