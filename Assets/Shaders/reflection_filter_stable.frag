#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_samplerless_texture_functions : require
#define STABILIZED_FILTER
#include "reflection_common.glsl"
#include "reflection_sample.glsl"

#include "reflection_reprojection.glsl"

// The inputs are the original VNDF sample and its visibility weight. Trace
// misses count as valid observations of zero coverage. An invalid sample
// (a direction under the receiver) has zero weight, not a sky observation.
vec4 observation(ivec2 cell, SampleGeometry s, out float weight) {
    vec4 ray = texelFetch(rawHits, cell, 0);
    weight = ray.a;
    ray.a = s.range > 0u ? 1.0 : 0.0;
    return ray;
}

float luminance(vec3 v) { return dot(v, vec3(0.2126, 0.7152, 0.0722)); }

bool movedRigid(uint key) {
    // Key zero denotes a miss. High values are reserved for skinned hits.
    uint slot = (key - 1u) & 127u;
    return key > 0u && key <= 128u && (pc.movedRigidHits[slot >> 5u] & (1u << (slot & 31u))) != 0u;
}

struct Neighborhood {
    vec4 light;
    vec4 lo;
    vec4 hi;
    float sigma;
    float support;
    float secondPeak;
    uint peakKey;
};

Neighborhood gather(ivec2 cell, SampleGeometry s, vec3 offset, float gloss) {
    float centerWeight;
    vec4 center = observation(cell, s, centerWeight);
    Neighborhood result = Neighborhood(center, center, center, 0.0, 0.0, 0.0, s.key);
    float spatial = pc.filterParams.y;
    if (spatial <= 0.0 && (pc.mode.z & 2u) == 0u) return result;
    float plane = max(0.012, s.z * 0.004);
    float edge = mix(0.992, 0.90, gloss * smoothstep(0.1, 0.45, s.rough));
    float radius = mix(0.32, 1.0, smoothstep(0.08, 0.24, s.rough));
    vec4 sum = vec4(0);
    float weights = 0.0;
    float first = peak(center.rgb), second = 0.0;
    vec3 brightest = center.rgb;
    float brightestWeight = -1.0;
    float l = luminance(center.rgb);
    vec2 moments = vec2(l, l*l) * centerWeight;
    for (int y=-1; y<=1; ++y) for (int x=-1; x<=1; ++x) {
        if (x == 0 && y == 0) continue;
        ivec2 q = cell + ivec2(x,y);
        if (!inside(q)) continue;
        SampleGeometry b = unpackGeometry(texelFetch(rawInfo, q, 0).xy);
        if (b.z == 0.0 || abs(s.rough - b.rough) > 0.085) continue;
        float w = smoothstep(edge, 0.9997, dot(b.n, s.n));
        float dz = abs(dot(sampleOffset(q, b) - offset, s.n));
        w *= 1.0 - smoothstep(plane, plane * 3.0, dz);
        if (w < 0.01) continue;
        float visibilityWeight;
        vec4 c = observation(q, b, visibilityWeight);
        w *= visibilityWeight * (x*y == 0 ? radius : 0.7 * radius * radius);
        if (w <= 0.0) continue;
        float p = peak(c.rgb);
        second = max(second, min(p, first));
        if (p > first) {
            first = p;
            result.peakKey = b.key;
            brightest = c.rgb;
            brightestWeight = w;
        }
        result.lo = min(result.lo, c);
        result.hi = max(result.hi, c);
        float v = luminance(c.rgb);
        moments += w * vec2(v, v*v);
        sum += w * c;
        weights += w;
    }
    result.secondPeak = second;
    // Compress the unsupported part of a single spike. The variance must
    // describe the signal that reaches the temporal pass, not the original
    // firefly, or one ray can open the history bounds for the entire patch.
    if (weights > 0.5 && first > 0.08 && spatial > 0.0) {
        float knee = 0.08 + 2.0 * second;
        float excess = max(0.0, first - knee);
        float reduction = spatial * smoothstep(0.09, 0.22, s.rough);
        float trim = (excess - excess / (1.0 + reduction * excess / knee)) / first;
        float v = luminance(brightest);
        float w = brightestWeight < 0.0 ? centerWeight : brightestWeight;
        moments -= w * vec2(v, v*v*(2.0-trim)) * trim;
        if (brightestWeight < 0.0) center.rgb *= 1.0 - trim;
        else sum.rgb = max(sum.rgb - brightest * (brightestWeight * trim), vec3(0));
    }
    float w = spatial * gloss;
    result.light = (center * centerWeight + sum * w) / max(1e-5, centerWeight + weights * w);
    float support = centerWeight + weights;
    result.support = centerWeight + weights * w > 1e-5 ? support : 0.0;
    moments /= max(1e-5, support);
    result.sigma = sqrt(max(0.0, moments.y - moments.x * moments.x));
    return result;
}

void main() {
    ivec2 cell = ivec2(gl_FragCoord.xy);
    info = texelFetch(rawInfo, cell, 0).xy;
    filtered = vec4(0);
    if (info.x == 0u) return;
    SampleGeometry s = unpackGeometry(info);
    vec3 offset = sampleOffset(cell, s);
    float gloss = glossyAmount(s.rough);
    Neighborhood patchData = gather(cell, s, offset, gloss);
    // Fold in the screen sample belonging to this exact trace cell after
    // filtering the ray footprint. Its share can then be reconstructed with
    // the same corner and bilateral weights in the full-resolution resolve.
    float share = screenHistoryShare(s.rough);
    if (share > 0.0) {
        vec4 screen = screenHit(receiverPixel(cell, int(s.corner)));
        float h = share * screen.a;
        vec4 sampleColor = vec4(screen.rgb, 1.0);
        patchData.light = mix(patchData.light, sampleColor, h);
        patchData.lo = mix(patchData.lo, sampleColor, h);
        patchData.hi = mix(patchData.hi, sampleColor, h);
        patchData.secondPeak = mix(patchData.secondPeak, peak(sampleColor.rgb), h);
        patchData.sigma *= 1.0 - h;
        patchData.support = max(patchData.support, h);
    }
    filtered = patchData.light;
    vec4 history;
    float age, travel;
    uint priorKey;
    if (reproject(cell, s, offset, gloss, history, age, travel, priorKey)) {
        bool moved = movedRigid(priorKey);
        // Retain the last contributing rigid instance across a stochastic miss.
        if (gloss > 0.0 && s.range == 0u && !moved && history.a > 0.01)
            info.y |= priorKey << 17u;
        if (patchData.support <= 0.0) {
            // An invalid VNDF direction carries no evidence for or against
            // the previous hit. Keep it without incrementing the sample age.
            if (moved) return;
            filtered = history;
            info.y |= uint(max(1.0, round(age))) << 26u;
            return;
        }
        // Narrow stochastic lobes still alternate across silhouettes.
        // Only deterministic mirrors use the tight per-channel clamp.
        float broad = smoothstep(0.0, 0.1, gloss);
        float eyeTravel = length(pc.eyeDelta.xyz);
        float translation = eyeTravel / max(0.05, s.z);
        float motion = max(smoothstep(1.4, 3.5, travel), smoothstep(0.0001, 0.0015, translation));
        float response = motion * pc.eyeDelta.w;
        float parallax = smoothstep(0.0001, 0.003, eyeTravel) * pc.eyeDelta.w;

        // A thin receiver may have no compatible neighbors. Limit a bright
        // impulse only if neither history nor a second sample supports it.
        // Keep the hue, leave coverage alone, and ease off during motion.
        float value = peak(filtered.rgb);
        // A moving light may enter the reflection without changing the
        // previous hit or its hue. Check support across this footprint so
        // a lone GGX outlier cannot force a history reset.
        bool arrived = gloss > 0.0 && patchData.peakKey != priorKey && movedRigid(patchData.peakKey)
                    && patchData.secondPeak > 0.015 + 0.5 * value
                    && peak(filtered.rgb - history.rgb) > 0.55 * (0.012 + value);
        float knee = 0.05 + 2.0 * max(peak(history.rgb), patchData.secondPeak);
        if (!arrived && !moved && skinSpeed(s) == 0u && value > knee && gloss > 0.04 && pc.filterParams.y > 0.0) {
            float amount = pc.filterParams.y * smoothstep(0.04, 0.28, gloss)
                         * smoothstep(0.25, 2.0, age) * (1.0 - max(response, parallax));
            float excess = value - knee;
            filtered.rgb *= (knee + excess / (1.0 + amount * excess / knee)) / value;
            // The unfiltered lower bound must not force the impulse back in.
            patchData.lo.rgb = min(patchData.lo.rgb, filtered.rgb);
        }
        float confidence = smoothstep(0.8, 3.5, patchData.support);
        float now = luminance(filtered.rgb);
        float old = luminance(history.rgb);
        float sigma = patchData.sigma;
        float delta = abs(now - old);
        float spread = sigma * pc.filterParams.w;
        float change = smoothstep(0.45, 1.0, delta / (0.01 + max(now, old) + spread));
        float coverageDelta = abs(filtered.a - history.a);
        // Retain sparse signals when a rough lobe briefly misses. A previously
        // solid hit that disappears across the whole neighborhood is a cut.
        bool emptyPatch = patchData.hi.a == 0.0;
        // A moving object can vacate a stationary reflector even though
        // the primary depth, normal and motion vector did not change.
        bool cleared = emptyPatch && history.a > (moved ? 0.10 : mix(0.1, 0.78, broad));
        bool cut = arrived || cleared || (patchData.lo.a > 0.99 && history.a < 0.18 && moved);
        float reactive = max(change, smoothstep(0.28, 0.8, coverageDelta));
        vec4 margin = (patchData.hi - patchData.lo) * 0.05;
        margin += min(patchData.hi, vec4(0.002,0.002,0.002,0.0));
        vec4 mirror = clamp(history, patchData.lo - margin, patchData.hi + margin);
        // Clip in luminance along the current-to-history line to avoid
        // introducing colors from unrelated R, G and B extrema.
        float radius = spread + 0.01 + mix(0.45, 0.08, response) * max(now,old);
        float retain = min(1.0, radius / max(delta, 1e-6));
        retain = mix(retain, 1.0, (1.0 - response) * (1.0 - reactive) * 0.85);
        vec4 glossy = mix(filtered, history, retain);
        // A moving footprint needs tighter per-channel bounds, especially
        // when two differently colored objects have the same luminance.
        vec4 slack = 0.14 * (patchData.hi - patchData.lo)
                   + min(patchData.hi, vec4(0.008,0.008,0.008,0.05));
        vec4 bounded = clamp(history, patchData.lo - slack, patchData.hi + slack);
        // A moving object can expose a different hit of equal brightness.
        // Test the RGB envelope, including footprints that contain a miss.
        vec3 lost = max(vec3(0.0), history.rgb - bounded.rgb) / (history.rgb + 0.002);
        float absent = peak(lost) * smoothstep(0.002, 0.04, peak(patchData.hi.rgb));
        float outside = peak(abs(history.rgb - bounded.rgb)) / (0.008 + max(peak(history.rgb), peak(filtered.rgb)));
        if (moved && priorKey != s.key && max(absent, outside) > 0.12 && patchData.support >= 1.0)
            cut = true;
        if (!emptyPatch) {
            float mismatch = max(absent, patchData.lo.a > 0.99 ? outside : 0.0);
            glossy = mix(glossy, bounded, smoothstep(0.35, 0.85, mismatch) * confidence);
            if (absent > 0.90 && history.a > 0.55 && patchData.support > 2.0) cut = true;
        }
        // A wide lobe can legitimately alternate between geometry and sky.
        // Avoid pushing it to the instantaneous extrema on every camera step.
        float width = smoothstep(0.15, 0.35, s.rough);
        // Small translations can slide a reflection over a distant receiver
        // even when the projected surface moves less than one pixel. Tighten
        // its color bounds without shortening the whole history. Projection
        // jitter alone never changes the eye position.
        float sweep = max(max(response, parallax), moved ? 0.85 : 0.0) * mix(1.0, 0.45, width);
        vec4 clipped = mix(mirror, mix(glossy, bounded, sweep), broad);
        // A fixed glossy pixel at a bright silhouette can alternate between
        // a full neighborhood of misses and multiple hits. A single empty
        // frame is weak evidence there. Keep a soft clip, but still discard
        // old color when the patch consistently sees a different surface.
        float narrow = 1.0 - smoothstep(0.10, 0.50, gloss);
        if (gloss > 0.0 && narrow > 0.0 && !moved && !arrived && !skinHit(s) && max(motion, parallax) < 0.05) {
            if (narrow > 0.5)
                cut = absent > 0.90 && patchData.lo.a > 0.98 && patchData.support > 2.0;
            clipped = mix(clipped, history, 0.8 * narrow);
        }
        history = clipped;

        // Keep the variance-reducing feedback on broad lobes during a slow
        // pan. Pull down the cap for rapid motion or a newly visible surface.
        float fast = max(smoothstep(5.0, 24.0, travel), smoothstep(0.02, 0.18, translation));
        age = min(age, mix(pc.filterParams.z - 1.0, 2.0, fast * pc.eyeDelta.w));
        age = mix(age, min(age, 2.0), confidence * reactive * mix(0.5, 1.0, response));
        if (cut) age = 0.0;
        filtered = mix(filtered, history, age / (1.0 + age));
    } else age = 0.0;
    info.y |= uint(round(age + 1.0)) << 26u;
    filtered = clamp(filtered, vec4(0), vec4(65504.0,65504.0,65504.0,1.0));
    // Round before the render target write so long histories are not
    // systematically biased toward darker radiance and lower coverage.
    filtered = vec4(unpackHalf2x16(packHalf2x16(filtered.xy)), unpackHalf2x16(packHalf2x16(filtered.zw)));
}
