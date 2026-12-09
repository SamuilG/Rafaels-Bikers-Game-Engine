#ifndef STEER_SCAN_GAUSSIAN_COMMON_GLSL
#define STEER_SCAN_GAUSSIAN_COMMON_GLSL

const float EmptyViewDistance = 65504.0;
// Keep even a ring full of coincident unit-range colors and weights below the half-float limit.
const float ScanAccumulationScale = 1.0 / 32.0;

bool hasScanDepth(float distance) {
    return distance > 0.0 && distance < EmptyViewDistance;
}

float sameLayerTolerance(float viewDistance) {
    // A small local slab allows smoothly sloped surfaces and half-float depth rounding.
    return max(0.045, 0.008 * viewDistance);
}

vec4 normalizedSplat(vec4 accumulation) {
    if (accumulation.a <= 0.0 || any(isinf(accumulation))) return vec4(0.0);
    float opacity = 1.0 - exp2(-3.4 * accumulation.a / ScanAccumulationScale);
    return vec4(accumulation.rgb / accumulation.a, opacity);
}

#endif
