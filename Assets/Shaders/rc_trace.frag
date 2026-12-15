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

vec4 traceInterval(vec3 origin, vec3 direction, ivec2 receiver, float start, float end, out bool extend) {
    vec4 base = ssgi.projection * vec4(origin, 1.0);
    vec4 slope = ssgi.projection * vec4(direction, 0.0);
    int steps = rcSteps();
    float stride = (end - start) / float(steps);
    // A ray leaving the screen is open but has no visible continuation.
    // Do not import a different probe's light beyond the image boundary.
    vec4 last = base + slope * end;
    extend = last.z >= 0.0 && last.z <= last.w && all(lessThan(abs(last.xy), vec2(last.w)));
    if (emptyInterval(base + slope * (start + stride), last)) return openRay;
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

        // Locate the first crossing even when the coarse endpoint is inside
        // the slab. Otherwise a small camera movement can change the source
        // texel by a whole step at an emitter boundary.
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
                depth = d;
            } else low = mid;
        }
        // Reject unresolved silhouettes, portals and backfaces without
        // importing light from a farther cascade through the blocker.
        extend = false;
        float delta = -(origin.z + direction.z * t) - linearDepth(depth);
        if (delta > thickness || texelFetch(ssgiBright, pixel, 0).a > 1.5) return vec4(0.0);
        vec3 normal = texelFetch(ssgiNormal, pixel, 0).xyz;
        if (dot(normal, normal) < 0.25) return vec4(0.0);
        float facing = dot(rcRotation() * normalize(normal), -direction);
        float edge = min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y));
        float weight = smoothstep(0.02, 0.2, facing) * smoothstep(0.0, 0.04, edge) *
            (1.0 - smoothstep(ssgi.radius * 0.8, ssgi.radius, t)) *
            (1.0 - smoothstep(thickness * 0.65, thickness, delta));
        return vec4(texelFetch(radianceSource, pixel, 0).rgb * weight, 0.0);
    }
    return openRay;
}

// Interpolate each angular child independently. A hit in one half of a
// coarse bin must not block or admit light in the other half.
void extendIntervals(ivec2 receiver, vec3 position, vec3 normal, int spacing,
                     ivec2 bins, ivec2 child, ivec2 axis,
                     bvec2 extend, inout vec4 a, inout vec4 b) {
    vec2 grid = vec2(receiver) / float(spacing) - 0.5;
    vec2 f = fract(grid);
    vec4 sumA = vec4(0.0);
    vec4 sumB = vec4(0.0);
    float total = 0.0;
    for (int y = 0; y <= 1; ++y) for (int x = 0; x <= 1; ++x) {
        ivec2 probe = clamp(ivec2(floor(grid)) + ivec2(x, y), ivec2(0), rcGrid(spacing) - 1);
        vec2 bilinear = mix(1.0 - f, f, vec2(x, y));
        float w = bilinear.x * bilinear.y * rcWeight(receiver, rcPixel(probe, spacing), spacing, position, normal);
        if (w <= 0.0) continue;
        ivec2 texel = probe * bins + child;
        sumA += w * texelFetch(rcIntervals, texel, 0);
        sumB += w * texelFetch(rcIntervals, texel + axis, 0);
        total += w;
    }
    // Fade unsupported intervals to an open ray. Normalizing one almost
    // rejected neighbor to full brightness causes flashes at silhouettes.
    float support = max(total, 0.2);
    if (extend.x) a = (sumA + openRay * (support - total)) / support;
    if (extend.y) b = (sumB + openRay * (support - total)) / support;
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
    vec3 position = rcPosition(receiver, guide.w);
    vec3 origin = position + normal * clamp(guide.w * 0.0008, 0.002, 0.025);
    float scale = ssgi.viewAxes[2].w;
    float end = ssgi.radius * pow(scale, float(level + 1 - rcCount()));
    float start = level == 0 ? 0.0 : end / scale;
    // C0 retains the exact direction used by cosine resolve. Larger probes
    // cover many receivers, so split their cone along the next cascade's axis.
    vec2 phase = rcPhase(probe);
    ivec2 axis = (level & 1) == 0 ? ivec2(1, 0) : ivec2(0, 1);
    ivec2 child = bin + bin * axis;
    ivec2 childBins = rcBins(level + 1);
    vec3 direction = level == 0 ? rcDirection(bin, bins, phase) : rcDirection(child, childBins, phase);
    vec4 a = openRay;
    bool extendA = false;
    if (dot(normal, direction) > 0.0)
        a = traceInterval(origin, direction, receiver, start, end, extendA);
    vec4 b = a;
    bool extendB = extendA;
    if (level > 0) {
        vec3 other = rcDirection(child + axis, childBins, 1.0 - phase);
        b = openRay;
        extendB = false;
        if (dot(normal, other) > 0.0)
            b = traceInterval(origin, other, receiver, start, end, extendB);
    }
    if ((extendA || extendB) && level + 1 < rcCount())
        extendIntervals(receiver, position, normal, rcSpacing(level + 1),
            childBins, child, axis, bvec2(extendA, extendB), a, b);
    interval = 0.5 * (a + b);
}
