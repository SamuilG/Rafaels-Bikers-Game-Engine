#version 450
#extension GL_GOOGLE_include_directive : require
#include "rc_common.glsl"

layout(location = 0) out vec4 indirect;

// Integrate incoming radiance times cosine. Normalize by the sampled cosine
// integral to obtain irradiance / pi, as expected by the SSGI material pass.
vec4 integrateProbe(ivec2 probe, ivec2 bins, vec3 normal) {
    vec2 phase = rcPhase(probe);
    vec4 sum = vec4(0.0);
    float total = 0.0;
    // rcDirection pairs each bin with its antipode. Exactly one is in
    // the receiver hemisphere, even if its normal differs from the probe.
    for (int y = 0; y < bins.y; ++y) for (int x = 0; x < bins.x / 2; ++x) {
        ivec2 bin = ivec2(x, y);
        float projected = dot(normal, rcDirection(bin, bins, phase));
        if (projected < 0.0) bin = ivec2(x + bins.x / 2, bins.y - 1 - y);
        float cosine = abs(projected);
        vec4 ray = texelFetch(rcIntervals, probe * bins + bin, 0);
        sum += vec4(ray.rgb, 1.0 - ray.a) * cosine;
        total += cosine;
    }
    return sum / max(total, 0.001);
}

void main() {
    indirect = vec4(0.0);
    ivec2 pixel = ssgiFullPixel(ivec2(gl_FragCoord.xy));
    vec4 guide = surfaceGuide(pixel);
    if (guide.w <= 0.0) return;
    int level = rcLevel();
    int spacing = rcSpacing(level);
    ivec2 bins = rcBins(level);
    vec3 normal = rcRotation() * guide.xyz;
    vec3 position = rcPosition(pixel, guide.w);
    int debug = rcDebugView();
    if (debug >= 1 && debug <= 3) {
        ivec2 probe = pixel / spacing;
        ivec2 center = rcPixel(probe, spacing);
        vec4 surface = surfaceGuide(center);
        if (surface.w <= 0.0) return;
        if (debug == 1) {
            bool dotPixel = all(equal(pixel / 2, center / 2));
            indirect = vec4(dotPixel ? vec3(0.1, 1.0, 0.4) : vec3(0.012), 1.0);
            return;
        }
        vec4 integrated = integrateProbe(probe, bins, rcRotation() * surface.xyz);
        indirect = vec4(debug == 2 ? integrated.rgb : vec3(1.0 - integrated.a), 1.0);
        return;
    }
    vec2 grid = vec2(pixel) / float(spacing) - 0.5;
    vec2 f = fract(grid);
    vec4 sum = vec4(0.0);
    float total = 0.0;
    for (int y = 0; y <= 1; ++y) for (int x = 0; x <= 1; ++x) {
        ivec2 probe = clamp(ivec2(floor(grid)) + ivec2(x, y), ivec2(0), rcGrid(spacing) - 1);
        vec2 bilinear = mix(1.0 - f, f, vec2(x, y));
        float w = bilinear.x * bilinear.y * rcWeight(pixel, rcPixel(probe, spacing), spacing, position, normal);
        if (w > 0.0) sum += integrateProbe(probe, bins, normal) * w;
        total += w;
    }
    indirect = clamp(sum / max(total, 0.05), vec4(0.0), vec4(65504.0, 65504.0, 65504.0, 1.0));
    if (debug == 4) indirect.rgb = vec3(indirect.a);
}
