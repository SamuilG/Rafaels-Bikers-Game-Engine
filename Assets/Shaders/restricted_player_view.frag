#version 450
#extension GL_GOOGLE_include_directive : require

#include "tonemap.glsl"

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) uniform sampler2D sceneColor;
layout(set = 1, binding = 0) uniform sampler2D sceneDepth;
layout(set = 2, binding = 0) uniform sampler2D sceneSsao;
layout(set = 2, binding = 1) uniform sampler2D headlightScattering;
layout(set = 2, binding = 2) uniform sampler2D playerDepth;
layout(set = 2, binding = 3) uniform sampler2D scanMask;
layout(std140, set = 2, binding = 4) uniform TerrainScanFrustum {
    mat4 viewFromWorld;
    vec4 tanHalfFovAndClip;
} scanner;

layout(push_constant) uniform RestrictedVision {
    mat4 worldFromClip;
    vec4 playerPositionAndSrgbOutput;
    vec4 headlight; // Exposure, enabled, input-resolution jitter UV offset.
    vec4 acesCurve;
    vec4 acesOptions; // ACES parameters, simulation time, flags (snapshot = 1, DLSS = 2).
} pc;

vec3 worldPosition(vec2 ndc, float depth) {
    vec4 world = pc.worldFromClip * vec4(ndc, depth, 1.0);
    return world.xyz / world.w;
}

bool visiblePlayerPixel(ivec2 pixel, vec2 ndc, vec3 scenePosition, bool reconstructedDepth) {
    float actorDepth = texelFetch(playerDepth, pixel, 0).r;
    if (actorDepth >= 1.0) return false;
    vec3 separation = worldPosition(ndc, actorDepth) - scenePosition;
    // DLSS reconstructs scene depth from jittered lower-resolution input, so
    // its sample can be offset from the unjittered player depth at this pixel.
    float tolerance = reconstructedDepth ? 0.075 : 0.01;
    return dot(separation, separation) <= tolerance * tolerance;
}

// A centered difference is stable on a slope. At silhouettes use only the
// side closer to the center so a foreground object doesn't tilt the ground.
float depthSlope(ivec2 pixel, ivec2 stepPx, ivec2 extent, float depth) {
    float left = texelFetch(sceneDepth, clamp(pixel - stepPx, ivec2(0), extent - 1), 0).r;
    float right = texelFetch(sceneDepth, clamp(pixel + stepPx, ivec2(0), extent - 1), 0).r;
    float a = depth - left;
    float b = right - depth;
    if (any(lessThan(pixel, stepPx)) || left >= 1.0) return b;
    if (any(greaterThanEqual(pixel + stepPx, extent)) || right >= 1.0) return a;
    if (abs(a) > 2.0 * abs(b)) return b;
    if (abs(b) > 2.0 * abs(a)) return a;
    return 0.5 * (a + b);
}

#include "scan_marker.glsl"

vec3 terrainScan(vec3 base, vec3 position, float invW, ivec2 pixel, ivec2 extent, float depth, bool reconstructedDepth) {
    // Reconstruct from the rider's depth, but clip against the parked free camera.
    vec3 local = (scanner.viewFromWorld * vec4(position, 1.0)).xyz;
    float forward = -local.z;
    vec4 limits = scanner.tanHalfFovAndClip;
    if (limits.w <= limits.z || forward < limits.z || any(greaterThan(abs(local.xy), forward * limits.xy)))
        return base;

    int stepPx = reconstructedDepth ? 2 : 1;
    vec2 dz = vec2(depthSlope(pixel, ivec2(stepPx, 0), extent, depth),
                   depthSlope(pixel, ivec2(0, stepPx), extent, depth)) / float(stepPx);
    // Differentiate the homogeneous divide locally to recover the two world
    // displacements per pixel, without sampling a normal-mapped material.
    vec3 depthAxis = pc.worldFromClip[2].xyz - position * pc.worldFromClip[2].w;
    vec3 dx = (pc.worldFromClip[0].xyz * (2.0 / extent.x) + depthAxis * dz.x) / invW;
    vec3 dy = (pc.worldFromClip[1].xyz * (2.0 / extent.y) + depthAxis * dz.y) / invW;
    vec3 normal = normalize(cross(dy, dx));
    if (dot(normal, depthAxis) > 0.0) normal = -normal;
    if (normal.y < -0.15) return base;

    // Project the grid onto the ground, or onto a vertical plane for cliffs.
    // Invert its local pixel footprint so foreshortening affects the spacing
    // but never squashes a circle into a line.
    bool cliff = normal.y < 0.65;
    ivec2 axes = !cliff ? ivec2(0, 2) :
        (abs(normal.x) > abs(normal.z) ? ivec2(2, 1) : ivec2(0, 1));
    vec2 grid = vec2(position[axes.x], position[axes.y]);
    mat2 footprint = mat2(vec2(dx[axes.x], dx[axes.y]), vec2(dy[axes.x], dy[axes.y]));
    vec2 metersPerPixel = vec2(length(vec2(dx[axes.x], dy[axes.x])), length(vec2(dx[axes.y], dy[axes.y])));
    float scale = clamp(float(extent.y) / 800.0, 0.85, 1.6);
    // Thin rows and columns independently at grazing angles. The larger
    // crosses on walls need more space than rings on the road.
    float spacing = cliff ? 0.5 : 0.25;
    float pixelSpacing = (cliff ? 42.0 : 21.0) * scale;
    vec2 lod = max(log2(pixelSpacing * metersPerPixel / spacing), vec2(0.0));
    if (abs(determinant(footprint)) < 1e-12) return base;
    vec2 pitch = spacing * exp2(floor(lod));
    vec2 cell = round(grid / pitch);
    vec2 fade = mod(cell, 2.0) * smoothstep(0.0, 1.0, fract(lod));
    // Cross-fade alternate rows only. Even the coarsest grid stays visible.
    float visibility = (1.0 - fade.x) * (1.0 - fade.y);
    vec2 offset = inverse(footprint) * (grid - pitch * cell);
    if (!reconstructedDepth) offset += pc.headlight.zw * vec2(extent);
    if (max(abs(offset.x), abs(offset.y)) > 5.0 * scale) return base;

    float wave = mod(length(local) - 6.0 * pc.acesOptions.z + 9.0, 18.0) - 9.0;
    float pulse = 1.0 - smoothstep(0.0, 1.6, abs(wave));
    vec3 tint;
    float ink = markerDistance(offset, normal.y, scale, tint) - 0.4 * scale * pulse;
    float coverage = 1.0 - smoothstep(-0.65, 0.65, ink);
    return mix(base, tint, visibility * coverage * (0.68 + 0.32 * pulse));
}

void main() {
    const float farRadius = 15.0;
    ivec2 extent = textureSize(sceneDepth, 0);
    ivec2 pixel = clamp(ivec2(uv * vec2(extent)), ivec2(0), extent - 1);
    float depth = texelFetch(sceneDepth, pixel, 0).r;
    bool encoded = pc.playerPositionAndSrgbOutput.w < 0.5;
    bool scanMaskActive = (uint(pc.acesOptions.w) & 1u) != 0u;
    bool reconstructedDepth = (uint(pc.acesOptions.w) & 2u) != 0u;
    vec2 effectUv = reconstructedDepth ? uv + pc.headlight.zw : uv;
    vec3 visibleColor = vec3(0.0);
    if (depth < 1.0) {
        vec2 depthUv = (vec2(pixel) + 0.5) / vec2(extent);
        vec2 ndc = depthUv * 2.0 - 1.0;
        vec4 world = pc.worldFromClip * vec4(ndc, depth, 1.0);
        vec3 scenePosition = world.xyz / world.w;
        bool player = visiblePlayerPixel(pixel, ndc, scenePosition, reconstructedDepth);
        if (player || scanMaskActive) {
            float coverage = player ? 1.0 : texelFetch(scanMask, pixel, 0).r;
            vec3 surfaceColor = textureLod(sceneColor, uv, 0.0).rgb;
            visibleColor = coverage * (encoded ? srgbToLinear(surfaceColor) : surfaceColor);
        } else {
            float distanceFromPlayer = distance(scenePosition, pc.playerPositionAndSrgbOutput.xyz);
            if (distanceFromPlayer < farRadius) {
                float depthShade = 1.0 - smoothstep(0.0, farRadius, distanceFromPlayer);
                float aoVisibility = textureLod(sceneSsao, effectUv, 0.0).r;
                visibleColor = vec3(depthShade * (1.0 - aoVisibility));
            }
        }
        if (!player) visibleColor = terrainScan(visibleColor, scenePosition, world.w, pixel, extent, depth, reconstructedDepth);
    }
    if (pc.headlight.y > 0.0) {
        vec3 scattering = texture(headlightScattering, effectUv).rgb * pc.headlight.x;
        visibleColor += pc.acesOptions.y > 0.5 ? toneMapAces(scattering, pc.acesCurve, pc.acesOptions.x)
            : clamp(scattering, 0.0, 1.0);
    }
    color = vec4(encoded ? linearToSrgb(visibleColor) : visibleColor, 1.0);
}
