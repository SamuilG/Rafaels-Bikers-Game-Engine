#version 450
#extension GL_GOOGLE_include_directive : require
#include "rc_common.glsl"

layout(set = 0, binding = 3) uniform sampler2D radianceSource;
layout(set = 0, binding = 5) uniform sampler2D depthRanges;
layout(location = 0) out vec4 interval;

// Only skip if the entire projected segment fits in a single min/max tile
// and stays in front of it. The one-mip fallback always uses native depth.
bool emptyInterval(vec4 first, vec4 last) {
    int levels = textureQueryLevels(depthRanges);
    if (levels <= 1 || min(first.w, last.w) <= 0.0) return false;
    vec2 a = (0.5 * first.xy / first.w + 0.5) * vec2(ssgiSize());
    vec2 b = (0.5 * last.xy / last.w + 0.5) * vec2(ssgiSize());
    ivec2 lo = ivec2(floor(min(a, b) - 0.01));
    ivec2 hi = ivec2(floor(max(a, b) + 0.01));
    if (any(lessThan(lo, ivec2(0))) || any(greaterThanEqual(hi, ssgiSize()))) return false;
    ivec2 diff = lo ^ hi;
    int shift = max(2, 1 + findMSB(diff.x | diff.y));
    if (shift - 2 >= levels) return false;
    float nearest = texelFetch(depthRanges, lo >> shift, shift - 2).r;
    return nearest >= 1.0 || max(first.z / first.w, last.z / last.w) < nearest - 0.000001;
}

const vec4 openRay = vec4(0.0, 0.0, 0.0, 1.0);

vec4 traceInterval(vec3 origin, vec3 direction, ivec2 receiver, float start, float end) {
    vec4 base = ssgi.projection * vec4(origin, 1.0);
    vec4 slope = ssgi.projection * vec4(direction, 0.0);
    int steps = rcSteps();
    float stride = (end - start) / float(steps);
    if (emptyInterval(base + slope * (start + stride), base + slope * end)) return openRay;
    float thickness = ssgi.viewAxes[0].w;
    for (int i = 1; i <= steps; ++i) {
        float t = start + float(i) * stride;
        vec4 clip = base + slope * t;
        if (clip.w <= 0.0 || clip.z < 0.0 || clip.z > clip.w) break;
        vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
        if (any(lessThan(uv, vec2(0))) || any(greaterThanEqual(uv, vec2(1)))) break;
        ivec2 pixel = ivec2(uv * vec2(ssgiSize()));
        if (all(equal(pixel, receiver))) continue;
        float depth = texelFetch(ssgiDepth, pixel, 0).r;
        if (depth >= 1.0 || clip.z < depth * clip.w) continue;

        // Refine long steps before testing the surface slab. This keeps a
        // narrow emitter from falling between the endpoints of a far step.
        float delta = -(origin.z + direction.z * t) - linearDepth(depth);
        if (delta > thickness) {
            float low = t - stride;
            for (int j = 0; j < 3; ++j) {
                float mid = 0.5 * (low + t);
                vec4 test = base + slope * mid;
                vec2 coord = test.xy / test.w * 0.5 + 0.5;
                ivec2 tap = clamp(ivec2(coord * vec2(ssgiSize())), ivec2(0), ssgiSize() - 1);
                float d = texelFetch(ssgiDepth, tap, 0).r;
                if (d < 1.0 && test.z >= d * test.w && any(notEqual(tap, receiver))) {
                    t = mid;
                    pixel = tap;
                    uv = coord;
                    delta = -(origin.z + direction.z * mid) - linearDepth(d);
                } else low = mid;
            }
            if (delta > thickness) continue;
        }
        vec4 hit = surfaceGuide(pixel);
        // Opaque backfaces and portal pixels block farther light but emit none.
        if (hit.w <= 0.0) return vec4(0.0);
        float facing = dot(rcRotation() * hit.xyz, -direction);
        float edge = min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y));
        float weight = smoothstep(0.02, 0.2, facing) * smoothstep(0.0, 0.04, edge) *
            (1.0 - smoothstep(ssgi.radius * 0.8, ssgi.radius, t));
        return vec4(texelFetch(radianceSource, pixel, 0).rgb * weight, 0.0);
    }
    return openRay;
}

// A bin splits into two equal solid-angle children at the next level. Average
// both children and interpolate only between compatible surface probes.
vec4 fartherInterval(ivec2 receiver, vec3 position, vec3 normal, ivec2 bin, int level) {
    int spacing = rcSpacing(level + 1);
    ivec2 bins = rcBins(level + 1);
    ivec2 axis = (level & 1) == 0 ? ivec2(1, 0) : ivec2(0, 1);
    ivec2 child = bin + bin * axis;
    vec2 grid = vec2(receiver) / float(spacing) - 0.5;
    vec2 f = fract(grid);
    vec4 sum = vec4(0.0);
    float total = 0.0;
    for (int y = 0; y <= 1; ++y) for (int x = 0; x <= 1; ++x) {
        ivec2 probe = clamp(ivec2(floor(grid)) + ivec2(x, y), ivec2(0), rcGrid(spacing) - 1);
        vec2 bilinear = mix(1.0 - f, f, vec2(x, y));
        float w = bilinear.x * bilinear.y * rcWeight(rcPixel(probe, spacing), spacing, position, normal);
        ivec2 texel = probe * bins + child;
        sum += w * 0.5 * (texelFetch(rcIntervals, texel, 0) + texelFetch(rcIntervals, texel + axis, 0));
        total += w;
    }
    // Fade unsupported intervals to an open ray. Normalizing one almost
    // rejected neighbor to full brightness causes flashes at silhouettes.
    float support = max(total, 0.2);
    return (sum + openRay * (support - total)) / support;
}

void main() {
    int level = rcLevel();
    int spacing = rcSpacing(level);
    ivec2 bins = rcBins(level);
    ivec2 texel = ivec2(gl_FragCoord.xy);
    ivec2 probe = texel / bins;
    ivec2 bin = texel % bins;
    interval = openRay;
    if (any(greaterThanEqual(probe, rcGrid(spacing)))) return;
    ivec2 receiver = rcPixel(probe, spacing);
    vec4 guide = surfaceGuide(receiver);
    if (guide.w <= 0.0) return;
    vec3 normal = rcRotation() * guide.xyz;
    vec3 direction = rcDirection(bin, bins, rcPhase(probe));
    if (dot(normal, direction) <= 0.0) return;

    vec3 position = rcPosition(receiver, guide.w);
    vec3 origin = position + normal * clamp(guide.w * 0.0008, 0.002, 0.025);
    float scale = ssgi.viewAxes[2].w;
    float end = ssgi.radius * pow(scale, float(level + 1 - rcCount()));
    float start = level == 0 ? 0.0 : end / scale;
    vec4 local = traceInterval(origin, direction, receiver, start, end);
    interval = local;
    if (local.a > 0.0 && level + 1 < rcCount()) {
        vec4 farField = fartherInterval(receiver, position, normal, bin, level);
        interval = vec4(local.rgb + local.a * farField.rgb, local.a * farField.a);
    }
}
