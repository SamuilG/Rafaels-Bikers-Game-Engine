#version 450
#extension GL_GOOGLE_include_directive : require
#include "ssgi_common.glsl"

// Binding 3 holds guided moments or the Classic temporal result. On the
// vertical pass binding 1 (ssgiNormal) holds the previous normal and depth.
layout(set = 0, binding = 3) uniform sampler2D rtgiStats;
layout(set = 0, binding = 4) uniform sampler2D previousFiltered;
layout(set = 0, binding = 5) uniform sampler2D motionVectors;
layout(set = 0, binding = 6) uniform sampler2D temporalIndirect;
layout(set = 0, binding = 7) uniform sampler2D geometryGuide;
layout(location = 0) out vec4 filtered;

// A rare emitter hit can survive the first temporal pass and then light
// a whole filter footprint for one frame. Stabilize that estimate once,
// after both axes. Keep visibility on its existing, independent history.
vec3 stabilizeRtgi(ivec2 cell, vec3 normal, vec3 current, float variance, float taps) {
    float base = ssgi.viewAxes[1].w;
    if ((ssgi.flags & ssgiHistoryValid) == 0u || base <= 0.0 || rtgiDebug() >= 4u) return current;
    // The primary resolver restarts a newly visible receiver at age one.
    // Never reintroduce a rejected history, even on the static fast path.
    vec4 stats = texelFetch(rtgiStats, cell, 0);
    float age = rtgiGuided() ? stats.z : historyTrust(stats.a);
    if (age <= 1.0) return current;
    ivec2 pixel = ssgiFullPixel(cell);
    vec4 motion = texelFetch(motionVectors, pixel, 0);
    vec2 delta = motion.xy * vec2(ssgiSize());
    // Remove projection jitter only for classifying receiver motion.
    vec2 velocity = delta - ssgi.projection[1].xy;
    float speed2 = dot(velocity, velocity);
    if (!(motion.w >= 0.5 && motion.z > 0.0)) return current;
    // Only spend the extra reprojection taps on noisy, established guided
    // receivers. Use radiance variance, not sky coverage, for this RGB pass.
    float noisy = 0.0;
    if (rtgiGuided()) {
        float error = rtgiError(stats.xyz, 0.0);
        noisy = smoothstep(0.015, 0.10, error) * smoothstep(1.0, 5.0, age);
    }
    if (!(speed2 < 36.0 || (speed2 < 4096.0 && noisy > 0.0 && ssgi.viewAxes[1].x > 0.0))) return current;

    vec3 previous = vec3(0);
    float support = 0.0;
    // Avoid repeated bilinear blur from projection jitter on a static
    // surface. Edges and moving receivers still need per-tap validation.
    if (speed2 < 0.005 && acceptsGiHistory(texelFetch(ssgiNormal, cell, 0), normal, motion.z)) {
        previous = texelFetch(previousFiltered, cell, 0).rgb;
        support = 1.0;
    } else {
        vec2 p = vec2(pixel) + delta;
        if (any(lessThan(p, vec2(-0.5))) || any(greaterThanEqual(p, vec2(ssgiSize()) - 0.5))) return current;
        vec2 grid = ssgiHalfGrid(p);
        vec2 f = fract(grid);
        for (int y = 0; y <= 1; ++y) for (int x = 0; x <= 1; ++x) {
            vec2 bilinear = mix(1.0 - f, f, vec2(x, y));
            float w = bilinear.x * bilinear.y;
            if (w <= 0.0) continue;
            ivec2 tap = ivec2(grid) + ivec2(x, y);
            if (!acceptsGiHistory(texelFetch(ssgiNormal, tap, 0), normal, motion.z)) continue;
            previous += w * texelFetch(previousFiltered, tap, 0).rgb;
            support += w;
        }
        if (support < 0.0001) return current;
        previous /= support;
    }

    // The dimmest receivers see bright emitters very infrequently. Let them
    // converge longer at rest, then release the estimate quickly during motion.
    float previousLuma = rtgiLuma(previous);
    float dark = 1.0 - smoothstep(0.012, 0.15, previousLuma);
    float quiet = min(0.98, mix(base, 1.0, 0.66 * smoothstep(0.3, 0.94, base) * dark));
    float moving = min(base, 0.72) * (1.0 - smoothstep(1.0, 36.0, speed2));
    // Fade out on partial silhouettes and at extreme speed. A clean signal
    // keeps the short motion response, even on a flat surface.
    float transport = noisy * smoothstep(0.55, 0.98, support) * (1.0 - smoothstep(256.0, 4096.0, speed2));
    moving = max(moving, min(base, 0.24) * transport);
    float weight = mix(quiet, moving, smoothstep(0.01, 0.5, speed2));
    weight *= smoothstep(0.0, 0.13, support);
    if (rtgiGuided()) {
        float heat = mod(abs(stats.w), 2.0);
        weight *= ssgi.viewAxes[1].x * (1.0 - 0.7 * ssgi.viewAxes[1].z * smoothstep(0.01, 0.4, heat));
    }
    // Only a change shared by multiple scan lines should interrupt a
    // settled receiver. A lone emitter hit has a large vertical variance.
    float luma = rtgiLuma(current);
    float variation = sqrt(variance) / max(luma, 0.0001);
    float agreement = 1.0 - smoothstep(0.03, 0.13, variation);
    // Near black, tiny fluctuations can look like a coherent lighting step
    // after both filter axes. Relax only the static, noisy response.
    float floorLuma = 0.001 + 0.018 * dark * noisy * (1.0 - smoothstep(0.01, 0.5, speed2));
    float relativeChange = abs(luma - previousLuma) / (max(luma, previousLuma) + floorLuma);
    float change = smoothstep(0.03, 0.15, relativeChange);
    weight *= 1.0 - 0.85 * change * agreement * smoothstep(1.0, 3.0, taps);

    float frames = float(ssgi.frame);
    weight = min(weight, frames / (frames + 1.0));
    return rtgiHistoryFP16(vec4(mix(current, previous, weight), 0.0)).rgb;
}

// Follow each surface out from the center. A silhouette terminates a run
// even if a sample farther along the axis happens to match the receiver.
vec4 filterRtgi(ivec2 pixel, ivec2 size, vec4 center) {
    bool horizontal = (ssgi.flags & 128u) != 0u;
    ivec2 axis = horizontal ? ivec2(1,0) : ivec2(0,1);
    vec4 sum = historyLight(texelFetch(temporalIndirect, pixel, 0));
    // Track the variance between the horizontal estimates in the final axis.
    float second = rtgiLuma(sum.rgb);
    second *= second;
    float total = 1.0;
    const float kernel[9] = float[9](0.97, 0.88, 0.75, 0.60, 0.46, 0.32, 0.22, 0.13, 0.08);
    int radius = 7;
    float widen = 0.0;
    bool guided = rtgiGuided();
    if (guided) {
        vec4 m = texelFetch(rtgiStats, pixel, 0);
        uint view = rtgiDebug();
        if (view == 4u) {
            float sigma = sqrt(rtgiVariance(m.xy));
            return vec4(vec3(sigma / (sigma + 0.04)), 1.0);
        }
        if (view == 5u) return vec4(vec3(m.z / 48.0), 1.0);
        if (view == 6u) {
            float work = abs(m.w);
            if (work >= 24.0) return vec4(1,0,0,1);
            if (work >= 16.0) return vec4(1,0,1,1);
            if (work >= 8.0) return vec4(1,1,0,1);
            return vec4(work < 2.0 ? vec3(0,0,1) : work < 4.0 ? vec3(0,1,0) : vec3(0,1,1), 1);
        }
        if (view == 7u) {
            float heat = mod(abs(m.w), 2.0);
            return vec4(m.w < 0.0 ? vec3(1,0.35,0) : vec3(min(0.8, 2.0 * heat)), 1.0);
        }
        float noise = rtgiError(m.xyz, sum.a);
        float need = max(1.0 - smoothstep(1.0, 12.0, m.z), smoothstep(0.02, 0.14, noise));
        widen = (0.025 + 0.875 * need) * ssgi.viewAxes[1].x;
        // Use the existing outer taps for moving surfaces. Preserve the
        // per-tap depth and normal checks on both axes.
        float travel = smoothstep(1.0, 49.0, motionPixelsSquared(texelFetch(motionVectors, ssgiFullPixel(pixel), 0)));
        widen = max(widen, 0.97 * travel * ssgi.viewAxes[1].x);
        radius = int(ceil(7.0 + 2.0 * widen));
    }
    for (int side = -1; side <= 1; side += 2) {
        float last = center.w;
        float continuity = 1.0;
        for (int i = 0; i < radius; ++i) {
            ivec2 tap = pixel + axis * (side * (i + 1));
            if (any(lessThan(tap, ivec2(0))) || any(greaterThanEqual(tap, size))) break;
            vec4 guide = texelFetch(geometryGuide, tap, 0);
            float limit = guided ? max(0.032, last * 0.021) : max(0.025, last * 0.02);
            float depth = 1.0 - smoothstep(limit, limit * 2.5, abs(guide.w - last));
            // A strongly perturbed texel should get a small vote without
            // terminating the whole row. Still stop at a depth or normal seam.
            float alignment = dot(center.xyz, guide.xyz);
            float normal = guided ? smoothstep(0.46, 0.93, alignment) : smoothstep(0.48, 0.94, alignment);
            float seam = smoothstep(guided ? 0.33 : 0.35, 0.68, alignment);
            continuity = min(continuity, depth * seam);
            if (continuity <= 0.0 || guide.w <= 0.0) break;
            last = guide.w;
            float w = continuity * normal * kernel[i];
            // Fade in each additional tap to avoid a popping radius.
            if (guided) w *= (1.0 + widen * float(i*i) * 0.045) * clamp(7.0 + 2.0*widen - float(i), 0.0, 1.0);
            vec4 s = historyLight(texelFetch(temporalIndirect, tap, 0));
            sum += s * w;
            if (!horizontal) {
                float lum = rtgiLuma(s.rgb);
                second += w * lum * lum;
            }
            total += w;
        }
    }
    vec4 result = sum / total;
    if (!horizontal) {
        float average = rtgiLuma(result.rgb);
        float variance = max(0.0, second / total - average * average);
        result.rgb = stabilizeRtgi(pixel, center.xyz, result.rgb, variance, total);
    }
    return result;
}

// Follow connected surfaces, rather than jumping a probe spacing at a time.
// A rejected guide closes the entire spoke, including any coplanar receiver
// behind that silhouette. Test depth locally so sloping floors stay connected.
vec4 filterRc(ivec2 pixel, ivec2 size, vec4 center) {
    // At 4 px probe spacing the fourth ring lands on the same checker
    // phase as the center and can reinforce alternating probe colors.
    int radius = min(8, 3 * rcSpacing(0) / 2);
    vec4 sum = texelFetch(temporalIndirect, pixel, 0);
    float total = 1.0;
    for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
        if (x == 0 && y == 0) continue;
        ivec2 axis = ivec2(x, y);
        float lastDepth = center.w;
        float visibility = 1.0;
        // Check every guide, but fetch radiance at half that rate. Adjacent
        // samples mostly interpolate the same four probes.
        for (int i = 2; i <= radius; i += 2) {
            ivec2 tap = pixel + axis * i;
            if (any(lessThan(tap, ivec2(0))) || any(greaterThanEqual(tap, size))) break;
            vec4 mid = texelFetch(geometryGuide, tap - axis, 0);
            float midDepth = mid.w;
            vec4 guide = texelFetch(geometryGuide, tap, 0);
            if (midDepth <= 0.0 || guide.w <= 0.0) break;
            float tolerance = max(0.025, lastDepth * 0.018);
            float gap = max(abs(lastDepth - midDepth), abs(midDepth - guide.w));
            visibility = min(visibility, 1.0 - smoothstep(tolerance, 2.5 * tolerance, gap));
            float facing = min(dot(center.xyz, mid.xyz), dot(center.xyz, guide.xyz));
            visibility = min(visibility, smoothstep(0.50, 0.90, facing));
            if (visibility <= 0.0) break;
            lastDepth = guide.w;
            float d = float(i) / float(radius);
            float kernel = (0.5 + d) / (1.0 + d * d * float(x * x + y * y));
            float w = kernel * visibility * smoothstep(0.75, 0.98, dot(center.xyz, guide.xyz));
            sum += texelFetch(temporalIndirect, tap, 0) * w;
            total += w;
        }
    }
    return sum / total;
}

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    if (rcDebugView() != 0) {
        filtered = texelFetch(temporalIndirect, pixel, 0);
        return;
    }
    ivec2 size = textureSize(temporalIndirect, 0);
    vec4 center = texelFetch(geometryGuide, pixel, 0);
    filtered = vec4(0.0);
    if (center.w <= 0.0) return;
    if (usesRtgi()) {
        filtered = filterRtgi(pixel, size, center);
        return;
    }
    if (usesRc()) {
        filtered = filterRc(pixel, size, center);
        return;
    }
    // Slices and rays sample per half pixel. Gather two rings without
    // bridging a gap in the guide or filtering across a portal silhouette.
    filtered = historyLight(texelFetch(temporalIndirect, pixel, 0));
    float total = 1.0;
    for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
        if (x == 0 && y == 0) continue;
        ivec2 axis = ivec2(x, y);
        ivec2 nearTap = clamp(pixel + axis, ivec2(0), size - 1);
        ivec2 farTap = clamp(pixel + axis * 2, ivec2(0), size - 1);
        vec4 nearGuide = texelFetch(geometryGuide, nearTap, 0);
        vec4 farGuide = texelFetch(geometryGuide, farTap, 0);
        float support = guideWeight(center, nearGuide);
        float d2 = float(x*x + y*y);
        float wn = support / (1.0 + 0.35 * d2);
        float wf = support * guideWeight(nearGuide, farGuide) /
            (1.0 + 1.4 * d2);
        filtered += historyLight(texelFetch(temporalIndirect, nearTap, 0)) * wn +
                    historyLight(texelFetch(temporalIndirect, farTap, 0)) * wf;
        total += wn + wf;
    }
    filtered /= max(total, 1e-5);
}
