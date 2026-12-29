#version 450
#extension GL_GOOGLE_include_directive : require
#include "scan_drone.glsl"

layout(set = 0, binding = 0) uniform sampler2D terrainDepth;
layout(location = 0) flat out int kind;
layout(location = 1) noperspective out vec3 coord;
layout(location = 2) flat out vec2 signal;

const vec2 corners[] = vec2[](vec2(-1,-1), vec2(1,-1), vec2(1,1),
                              vec2(-1,-1), vec2(1,1), vec2(-1,1));

void drawHull(vec2 corner) {
    // Rasterize only the projected bounds. The ray direction is affine in
    // NDC before normalization, so no per-fragment inverse is needed.
    mat4 m = pc.clipFromDrone;
    vec2 lo = vec2(1.0), hi = vec2(-1.0);
    for (int i = 0; i < 8; ++i) {
        vec3 side = vec3(i & 1, (i >> 1) & 1, (i >> 2) & 1) * 2.0 - 1.0;
        vec4 p = m * vec4(side * vec3(0.68, 0.24, 0.62) * pc.lensAndScale.w, 1.0);
        vec2 ndc = p.xy / max(p.w, 0.0001);
        lo = min(lo, ndc);
        hi = max(hi, ndc);
    }
    if (any(greaterThanEqual(lo, hi))) return;
    vec2 xy = mix(lo, hi, 0.5 + 0.5 * corner);
    coord = inverse(mat3(m[0].xyw, m[1].xyw, m[2].xyw)) * vec3(xy, 1.0);
    gl_Position = vec4(xy, 0.0, 1.0);
}

// Inverse of the scanner's Vulkan infinite perspective. Reconstruct at
// the sampled texel center, never between a silhouette and the sky.
bool sampleTerrain(ivec2 pixel, out vec3 hit) {
    ivec2 size = textureSize(terrainDepth, 0);
    pixel = clamp(pixel, ivec2(0), size - 1);
    float z = texelFetch(terrainDepth, pixel, 0).r;
    if (z >= 1.0) return false;
    vec2 ndc = (vec2(pixel) + 0.5) * (2.0 / vec2(size)) - 1.0;
    hit = vec3(ndc * pc.lensAndScale.xy * vec2(1,-1), -1.0) * (pc.lensAndScale.z / (1.0 - z));
    return true;
}

void main() {
    vec2 corner = corners[gl_VertexIndex];
    vec2 viewport = pc.viewportAndModes.xy;
    float time = pc.eyeAndTime.w;
    gl_Position = vec4(2,2,2,1);
    coord = vec3(0);
    signal = vec2(0);
    kind = hull;
    if (gl_InstanceIndex == 0) {
        drawHull(corner);
        return;
    }

    ivec2 size = textureSize(terrainDepth, 0);
    vec3 hit;
    if (gl_InstanceIndex >= 17) {
        kind = hiddenMarker;
        int index = gl_InstanceIndex - 17;
        ivec2 pixel = ivec2((vec2(index % 64, index / 64) + 0.5) * vec2(size) / vec2(64,36));
        if (!sampleTerrain(pixel, hit)) return;
        vec3 x, y;
        if (!sampleTerrain(pixel + ivec2(1,0), x) || !sampleTerrain(pixel + ivec2(0,1), y)) return;
        vec3 normal = normalize(cross(y - hit, x - hit));
        signal.x = dot(normal, pc.upAndDepth.xyz);
        if (signal.x < -0.15) return;
        signal.y = length(hit);
        // Keep a stable subset of the sample lattice when viewed edge-on.
        // Measure each axis perpendicular to its neighboring lines so that
        // oblique rows cannot pile up into a solid band at the horizon.
        vec4 p = projectDrone(hit);
        if (p.z < 0.0) return;
        vec4 px = projectDrone(x), py = projectDrone(y);
        vec2 dx = (px.xy / px.w - p.xy / p.w) * viewport * 0.5 * (float(size.x) / 64.0);
        vec2 dy = (py.xy / py.w - p.xy / p.w) * viewport * 0.5 * (float(size.y) / 36.0);
        float area = abs(determinant(mat2(dx, dy)));
        vec2 pitch = area / max(vec2(length(dy), length(dx)), vec2(0.001));
        vec2 stride = exp2(clamp(ceil(log2(7.0 / max(pitch, vec2(0.001)))), vec2(0), vec2(5)));
        if (any(notEqual(mod(vec2(index % 64, index / 64), stride), vec2(0)))) return;
    } else {
        // Eight independently phased traces. Search down the same column
        // when the swept ray misses, without attaching anything to the sky.
        int index = (gl_InstanceIndex - 1) / 2;
        kind = (gl_InstanceIndex & 1) == 1 ? beam : contact;
        float phase = float(index) * 2.39996;
        vec2 uv = vec2(0.5 + 0.43 * sin(time * 0.82 + phase),
                       0.59 + 0.29 * cos(time * 1.35 + phase * 1.7));
        bool found = false;
        for (int j = 0; j < 5; ++j) {
            if (sampleTerrain(ivec2(uv * vec2(size)), hit)) { found = true; break; }
            uv.y += 0.14;
            if (uv.y >= 1.0) break;
        }
        if (!found) return;
        signal.x = fract(time * 1.28 + phase);
        signal.y = 0.72 + 0.28 * sin(time * 3.0 + phase);
    }

    vec4 target = projectDrone(hit);
    if (kind == beam) {
        vec4 source = projectDrone(emitter * pc.lensAndScale.w);
        if (source.z <= 0.0 && target.z <= 0.0) return;
        // Clip before expanding the segment. The drone can be behind the
        // viewer, including the first frame after a camera switch.
        if (source.z < 0.0) source = mix(source, target, -source.z / (target.z - source.z));
        if (target.z < 0.0) target = mix(target, source, -target.z / (source.z - target.z));
        vec2 delta = (target.xy / target.w - source.xy / source.w) * viewport;
        if (dot(delta, delta) < 4.0) return;
        vec2 perp = normalize(vec2(-delta.y, delta.x));
        gl_Position = corner.x < 0.0 ? source : target;
        gl_Position.xy += perp * corner.y * 5.0 / viewport * gl_Position.w;
        coord.xy = vec2(corner.x * 0.5 + 0.5, corner.y);
    } else {
        if (target.z < 0.0) return;
        float sizePx = kind == contact ? 7.0 : 4.5;
        coord.xy = corner * sizePx;
        gl_Position = target;
        gl_Position.xy += coord.xy * 2.0 / viewport * target.w;
    }
}
