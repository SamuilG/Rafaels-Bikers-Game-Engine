#include "ssgi_common.glsl"

// Each probe owns a rectangular tile of equal solid-angle bins (azimuth, cos theta).
// The trace pass reads the next coarser atlas, the resolve pass reads the selected one.
layout(set = 0, binding = 4) uniform sampler2D rcIntervals;
int rcLevel() { return int((ssgi.flags >> 8) & 15u); }
int rcCount() { return int((ssgi.flags >> 12) & 15u); }
int rcSteps() { return int((ssgi.flags >> 16) & 255u); }
ivec2 rcBins(int level) {
    return ivec2(4 << ((level + 1) / 2), ((ssgi.flags & 128u) != 0u ? 4 : 2) << (level / 2));
}
ivec2 rcGrid(int spacing) { return (ssgiSize() + spacing - 1) / spacing; }
ivec2 rcPixel(ivec2 probe, int spacing) {
    return min(probe * spacing + spacing / 2, ssgiSize() - 1);
}
mat3 rcRotation() {
    return mat3(ssgi.viewAxes[0].xyz, ssgi.viewAxes[1].xyz, ssgi.viewAxes[2].xyz);
}

// Reconstruct from positive eye depth for both perspective and orthographic projections.
vec3 rcPosition(ivec2 pixel, float depth) {
    mat4 p = ssgi.projection;
    vec4 center = p[3] - p[2] * depth;
    return vec3(((2.0 * ssgiUv(pixel) - 1.0) * center.w - center.xy) /
        vec2(p[0].x, p[1].y), -depth);
}

// Keep the same directions on every frame, including when history is reset.
// Each 2x2 probe group covers all four quadrants of each angular bin. Scramble
// the quadrant order per group so a flat surface doesn't repeat a 2x2 pattern.
vec2 rcPhase(ivec2 probe) {
    uvec2 group = uvec2(probe) >> 1;
    uint key = group.x * 73856093u ^ group.y * 19349663u;
    key ^= key >> 16;
    key *= 0x7feb352du;
    key ^= key >> 15;
    uvec2 bits = uvec2(key, key >> 16);
    vec2 quadrant = vec2((uvec2(probe) ^ bits) & 1u);
    vec2 jitter = vec2((bits >> 1) & 32767u) / 32768.0;
    return 0.1 + 0.4 * (quadrant + jitter);
}
vec3 rcDirection(ivec2 bin, ivec2 bins, vec2 phase) {
    // Pair opposite azimuths across the equator to balance grazing rays.
    if (bin.x >= bins.x / 2) phase.y = 1.0 - phase.y;
    vec2 uv = (vec2(bin) + phase) / vec2(bins);
    float angle = 6.28318530718 * uv.x;
    float z = uv.y * 2.0 - 1.0;
    float ring = sqrt(max(0.0, 1.0 - z * z));
    return vec3(cos(angle) * ring, sin(angle) * ring, z);
}

// Use distance to the receiver plane as well as normal agreement. A grazing
// floor can span a large range of depths while still being a valid neighbor.
float rcWeight(ivec2 pixel, int spacing, vec3 position, vec3 normal) {
    vec4 guide = surfaceGuide(pixel);
    if (guide.w <= 0.0) return 0.0;
    float facing = dot(normal, rcRotation() * guide.xyz);
    vec3 offset = rcPosition(pixel, guide.w) - position;
    float clipW = ssgi.projection[3].w + ssgi.projection[2].w * position.z;
    float footprint = 2.0 * clipW * float(spacing) / (float(ssgiSize().y) * abs(ssgi.projection[1].y));
    float plane = abs(dot(normal, offset)) / max(0.015, footprint);
    return smoothstep(0.5, 0.93, facing) * (1.0 - smoothstep(0.18, 0.85, plane)) *
        (1.0 - smoothstep(4.0, 10.0, length(offset) / max(footprint, 0.01)));
}
