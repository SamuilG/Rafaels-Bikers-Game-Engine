#version 460
#extension GL_GOOGLE_include_directive : require
#include "ssao_geometry.glsl"
#include "ao_trace_parameters.glsl"

layout(location = 0) out float oAoColor;

layout(set = 0, binding = 0) uniform sampler2D uDepthMap;
layout(set = 0, binding = 1) uniform sampler2D uNormalMap;
layout(set = 0, binding = 2) uniform sampler2D uOccluderDepthMap;

layout(set = 0, binding = 3) uniform SceneUniforms {
    mat4 view;
    mat4 proj;
} uScene;

const float pi = 3.14159265359;
const int sliceCount = 3;
const int minStepsPerSide = 3;
const int maxStepsPerSide = 6;
const float baseBudgetRadiusPixels = 96.0;
const float fullBudgetRadiusPixels = 256.0;

float samplePhase(uint seed) {
    seed = (seed ^ (seed >> 16u)) * 0x7feb352du;
    seed = (seed ^ (seed >> 15u)) * 0x846ca68bu;
    seed ^= seed >> 16u;
    return float(seed >> 8u) * (1.0 / 16777216.0);
}

vec3 reconstructViewPosition(ivec2 pixel, vec2 inverseSize, float depth, mat4 inverseProjection) {
    vec2 ndc = (vec2(pixel) + 0.5) * (2.0 * inverseSize) - 1.0;
    vec4 position = inverseProjection * vec4(ndc, depth, 1.0);
    return position.xyz / position.w;
}

float searchHorizon(sampler2D occluder, ivec2 pixel, ivec2 size, mat4 inverseProjection,
    vec3 position, vec3 normal, vec3 toEye, vec3 tangent, vec2 direction,
    float radiusPixels, int stepCount, float jitter, float openCosine) {
    float horizon = openCosine;
    if (radiusPixels < 1.0) return horizon;

    vec2 inverseSize = 1.0 / vec2(size);
    float radius = pc.radius;
    float surfaceBias = pc.bias;
    float depthFadeStart = radius * clamp(pc.gtaoThickness, 0.0, 0.95);
    ivec2 previousPixel = pixel;
    float inverseStepCount = 1.0 / float(stepCount);
    for (int step = 0; step < stepCount; ++step) {
        float fraction = (float(step) + jitter) * inverseStepCount;
        float offset = mix(1.0, radiusPixels, fraction * fraction);
        ivec2 samplePixel = ivec2(floor(vec2(pixel) + 0.5 + direction * offset));
        if (any(lessThan(samplePixel, ivec2(0))) || any(greaterThanEqual(samplePixel, size))) break;
        if (all(equal(samplePixel, previousPixel))) continue;
        previousPixel = samplePixel;

        float depth = texelFetch(occluder, samplePixel, 0).r;
        if (depth >= 1.0) continue;
        vec3 delta = reconstructViewPosition(samplePixel, inverseSize, depth, inverseProjection) - position;
        float distanceSquared = dot(delta, delta);
        if (distanceSquared >= radius * radius || dot(delta, normal) <= surfaceBias) continue;

        // The normal offset and hemisphere test suppress self-occlusion from rounded texel coordinates.
        vec3 biasedDelta = delta - normal * surfaceBias;
        vec2 inSlice = vec2(dot(biasedDelta, tangent), dot(biasedDelta, toEye));
        if (inSlice.x <= 1e-5) continue;
        float cosine = inSlice.y * inversesqrt(dot(inSlice, inSlice));
        float distanceFade = 1.0 - smoothstep(radius * 0.5, radius, sqrt(distanceSquared));
        // Limit the influence of large depth jumps from the screen-space height field.
        float thicknessFade = 1.0 - smoothstep(depthFadeStart, radius, abs(delta.z));
        horizon = max(horizon, mix(openCosine, cosine, distanceFade * thicknessFade));
    }
    return horizon;
}

float arcIntegral(float theta, float normalView, float normalSide) {
    // Integral of (normalView * cos(theta) + normalSide * sin(theta)) * sin(theta).
    float s = sin(theta);
    return 0.5 * (normalView * s * s + normalSide * (theta - s * cos(theta)));
}

vec2 integrateSide(float horizonCosine, float boundaryCosine, float normalView, float normalSide) {
    float boundary = acos(clamp(boundaryCosine, -1.0, 1.0));
    float lowAngle = normalView >= 0.0 ? 0.0 : boundary;
    float openAngle = normalView >= 0.0 ? boundary : pi;
    float visibleAngle = clamp(acos(clamp(horizonCosine, -1.0, 1.0)), lowAngle, openAngle);
    float lowerIntegral = arcIntegral(lowAngle, normalView, normalSide);
    return vec2(arcIntegral(visibleAngle, normalView, normalSide),
        arcIntegral(openAngle, normalView, normalSide)) - lowerIntegral;
}

float evaluateGtao(sampler2D occluder, ivec2 pixel, ivec2 size, vec3 position, vec3 normal,
    mat4 inverseProjection) {
    bool perspective = uScene.proj[2][3] != 0.0;
    vec3 toEye = perspective ? normalize(-position) : vec3(0.0, 0.0, 1.0);
    vec2 ndcPerPixel = 2.0 / vec2(size);
    float normalView = dot(normal, toEye);
    float viewScale = perspective ? max(-position.z, 0.001) : 1.0;
    // Hash full-resolution receiver pixels so the pattern stays stable and avoids repeating diagonals.
    uint pixelSeed = uint(pixel.x) * 0x8da6b343u ^ uint(pixel.y) * 0xd8163841u;
    float angularPhase = samplePhase(pixelSeed ^ 0xcb1ab31fu);
    vec2 visibility = vec2(0.0);
    for (int slice = 0; slice < sliceCount; ++slice) {
        float angle = pi * (angularPhase + float(slice)) / float(sliceCount);
        vec2 direction = vec2(cos(angle), sin(angle));
        vec3 axis = (inverseProjection * vec4(ndcPerPixel * direction, 0.0, 0.0)).xyz;
        vec3 tangent = normalize(axis - toEye * dot(axis, toEye));
        float normalSide = dot(normal, tangent);
        float projectedLength = length(vec2(normalView, normalSide));
        if (projectedLength < 1e-5) continue;

        float radiusPixels = min(pc.gtaoMaxRadiusPixels, pc.radius / (viewScale * length(axis)));
        uint sliceSeed = pixelSeed ^ (uint(slice) * 0x9e3779b9u);
        float positiveJitter = mix(0.15, 0.85, samplePhase(sliceSeed ^ 0xaf723597u));
        float negativeJitter = mix(0.15, 0.85, samplePhase(sliceSeed ^ 0xd3a2646cu));
        int stepCount = minStepsPerSide;
        if (radiusPixels > baseBudgetRadiusPixels) {
            float largeRadius = clamp((radiusPixels - baseBudgetRadiusPixels) /
                (fullBudgetRadiusPixels - baseBudgetRadiusPixels), 0.0, 1.0);
            float budget = mix(float(minStepsPerSide), float(maxStepsPerSide), largeRadius);
            // Distribute fractional taps across pixels to avoid a band at each step-count threshold.
            stepCount = min(maxStepsPerSide, int(budget + samplePhase(sliceSeed ^ 0x68bc21ebu)));
        }
        float boundaryCosine = (normalView >= 0.0 ? -normalSide : normalSide) / projectedLength;
        float positiveOpen = normalView >= 0.0 ? boundaryCosine : -1.0;
        float negativeOpen = normalView >= 0.0 ? -boundaryCosine : -1.0;
        float positive = searchHorizon(occluder, pixel, size, inverseProjection, position, normal,
            toEye, tangent, direction, radiusPixels, stepCount, positiveJitter, positiveOpen);
        float negative = searchHorizon(occluder, pixel, size, inverseProjection, position, normal,
            toEye, -tangent, -direction, radiusPixels, stepCount, negativeJitter, negativeOpen);
        visibility += integrateSide(positive, boundaryCosine, normalView, normalSide);
        visibility += integrateSide(negative, -boundaryCosine, normalView, -normalSide);
    }
    // Normalize against the unoccluded slices so a clear surface stays white at every normal angle.
    return visibility.y > 1e-5 ? clamp(visibility.x / visibility.y, 0.0, 1.0) : 1.0;
}

void main() {
    oAoColor = 1.0;
    if (pc.strength <= 0.0 || pc.radius <= 0.0) return;

    ivec2 size = textureSize(uDepthMap, 0);
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    if (pc.halfResolution > 0.5) pixel = ssaoFullPixel(pixel, size);
    float depth = texelFetch(uDepthMap, pixel, 0).r;
    vec3 normal = texelFetch(uNormalMap, pixel, 0).xyz;
    if (depth >= 1.0 || dot(normal, normal) < 0.01) return;

    mat4 inverseProjection = inverse(uScene.proj);
    vec3 position = reconstructViewPosition(pixel, 1.0 / vec2(size), depth, inverseProjection);
    normal = normalize(mat3(uScene.view) * normal);
    // Portal backfaces cast AO via the occluder map. The receiver comes from the regular G-buffer.
    float visibility = pc.useOccluderDepth > 0.5
        ? evaluateGtao(uOccluderDepthMap, pixel, size, position, normal, inverseProjection)
        : evaluateGtao(uDepthMap, pixel, size, position, normal, inverseProjection);
    oAoColor = applyAoStrength(visibility);
}
