#version 450
#extension GL_GOOGLE_include_directive : require
#include "tonemap.glsl"
#include "scan_drone.glsl"
#include "scan_drone_model.glsl"
#include "scan_marker.glsl"

layout(set = 1, binding = 0) uniform sampler2D sceneDepth;
layout(location = 0) flat in int kind;
layout(location = 1) noperspective in vec3 coord;
layout(location = 2) flat in vec2 signal;
layout(location = 0) out vec4 color;

void main() {
    vec3 tint;
    float opacity = 1.0;
    gl_FragDepth = gl_FragCoord.z;
    if (kind == hull) {
        float scale = pc.lensAndScale.w;
        // This pass runs after temporal AA. Supersample thin rotor guards
        // only when the projected body is small enough to alias.
        vec2 offsets[] = vec2[](vec2(-3,-1), vec2(1,-3), vec2(-1,3), vec2(3,1));
        vec3 dx = dFdx(coord), dy = dFdy(coord);
        int count = pc.clipFromDrone[3].w * length(dy) > scale / 130.0 ? 4 : 1;
        int covered = 0;
        tint = vec3(0);
        gl_FragDepth = 1.0;
        for (int i = 0; i < count; ++i) {
            vec2 offset = count == 1 ? vec2(0) : offsets[i] * 0.125;
            vec3 ray = normalize(coord + dx * offset.x + dy * offset.y);
            float t;
            vec3 sampleColor;
            if (!traceDrone(pc.eyeAndTime.xyz / scale, ray, pc.eyeAndTime.w, t, sampleColor)) continue;
            vec4 clip = projectDrone(pc.eyeAndTime.xyz + ray * (t * scale));
            if (clip.z < 0.0 || clip.z > clip.w) continue;
            gl_FragDepth = min(gl_FragDepth, clip.z / clip.w);
            tint += sampleColor;
            ++covered;
        }
        if (covered == 0) discard;
        tint /= float(covered);
        opacity = float(covered) / float(count);
    } else if (kind == hiddenMarker) {
        // The visible surface already has a world-space grid. Fill only
        // occluded or far-clipped terrain, respecting the rider depth test.
        // Test the center once for the entire glyph. Comparing each fragment
        // to a sloping road would leave a half-ring on every visible surface.
        ivec2 center = clamp(ivec2(gl_FragCoord.xy - coord.xy), ivec2(0), textureSize(sceneDepth, 0) - 1);
        float scene = texelFetch(sceneDepth, center, 0).r;
        float bias = max(1.5e-6, 0.02 * abs(pc.upAndDepth.w) * gl_FragCoord.w);
        bool visibleSurface = scene < 1.0 && gl_FragCoord.z <= scene + bias;
        if (visibleSurface && pc.viewportAndModes.z < 1.5) discard;
        float wave = mod(signal.y - 6.0 * pc.eyeAndTime.w + 9.0, 18.0) - 9.0;
        float pulse = 1.0 - smoothstep(0.0, 1.6, abs(wave));
        float ink = markerDistance(coord.xy, signal.x, 0.84, tint);
        opacity = (1.0 - smoothstep(-0.6, 0.6, ink)) * (0.56 + 0.35 * pulse);
    } else if (kind == beam) {
        float pulse = 1.0 - smoothstep(0.0, 0.17, abs(coord.x - signal.x));
        float core = exp2(-20.0 * coord.y * coord.y);
        float glow = exp2(-4.0 * coord.y * coord.y);
        tint = mix(vec3(0.02, 0.64, 1.0), vec3(0.65, 1.0, 1.0), pulse * core);
        opacity = signal.y * (0.48 + 0.48 * pulse) * (core + 0.21 * glow);
    } else {
        float r = length(coord.xy);
        float ring = abs(r - 2.6 - 2.5 * signal.x);
        opacity = (1.0 - smoothstep(0.1, 1.2, ring)) * (1.0 - signal.x) + exp2(-0.48 * r * r);
        tint = vec3(0.26, 0.94, 1.0);
    }
    color = vec4(pc.viewportAndModes.w < 0.5 ? linearToSrgb(tint) : tint, min(1.0, opacity));
}
