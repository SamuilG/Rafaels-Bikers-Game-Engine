#version 460
#extension GL_GOOGLE_include_directive : require
#include "scan_gaussian_common.glsl"

layout(early_fragment_tests) in;
layout(location = 0) noperspective in vec2 shapeCoord;
layout(location = 1) flat in vec3 pointColor;
layout(location = 2) flat in uint pointShape;
layout(location = 3) in vec2 surfaceCoord;
layout(location = 4) flat in vec2 pointCenterPixels;
layout(location = 5) noperspective in float affineInverseViewDistance;
layout(location = 0) out vec4 accumulation;
layout(location = 1) out vec4 guide;

void main() {
    const uint SurfaceShape = 2u;
    vec2 coord = pointShape == SurfaceShape ? surfaceCoord : shapeCoord;
    float radiusSquared = dot(coord, coord);
    if (radiusSquared >= 1.0) discard;

    // Keep the existing truncated 2.5-sigma kernel and its peak contribution.
    const float exponent = -3.125;
    const float edge = exp(exponent);
    float weight = 0.85 * (exp(exponent * radiusSquared) - edge) / (1.0 - edge);
    if (weight <= 0.002) discard;
    accumulation = vec4(pointColor, 1.0) * (weight * ScanAccumulationScale);

    // MIN blending makes repeated centers count once in the density estimate.
    float centerDistance = length(gl_FragCoord.xy - pointCenterPixels);
    float centerCoverage = 1.0 - smoothstep(0.30, 1.05, centerDistance);
    float inverseDistance = affineInverseViewDistance > 0.0 ? affineInverseViewDistance : gl_FragCoord.w;
    float viewDistance = min(1.0 / inverseDistance, 65472.0);
    guide = vec4(viewDistance, -viewDistance, 1.0 - centerCoverage, 1.0);
}
