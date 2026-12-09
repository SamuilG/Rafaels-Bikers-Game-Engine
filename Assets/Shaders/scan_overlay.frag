#version 460
#extension GL_GOOGLE_include_directive : require
#include "tonemap.glsl"

layout(location = 0) noperspective in vec2 shapeCoord;
layout(location = 1) flat in vec3 pointColor;
layout(location = 2) flat in uint pointShape;
layout(location = 3) in vec2 surfaceCoord;
layout(location = 4) flat in vec2 pointCenterPixels;
layout(location = 5) noperspective in float affineInverseViewDistance;
layout(location = 0) out vec4 outColor;

layout(push_constant) uniform ScanOverlay {
    mat4 clipFromWorld;
    vec4 beamOrigin;
    vec2 invExtent;
    uint srgbOutput;
    uint mode;
} pc;

const uint Backdrop = 0u;
const uint Beam = 2u;
const uint SurfaceShape = 2u;

void main() {
    vec3 color;
    float alpha;
    if (pc.mode == Backdrop) {
        color = vec3(0.005, 0.009, 0.016);
        alpha = mix(0.84, 0.94, smoothstep(0.18, 1.27, length(shapeCoord)));
    } else if (pc.mode == Beam) {
        color = vec3(0.16, 0.52, 0.75);
        alpha = 0.18 * smoothstep(0.0, 0.2, shapeCoord.x) * (1.0 - 0.5 * shapeCoord.x)
            * (1.0 - smoothstep(0.0, 1.0, abs(shapeCoord.y)));
    } else if (pointShape != 0u) {
        vec2 coord = pointShape == SurfaceShape ? surfaceCoord : shapeCoord;
        float radiusSquared = dot(coord, coord);
        if (radiusSquared >= 1.0) discard;
        const float radiusInSigmas = 2.5;
        const float exponent = -0.5 * radiusInSigmas * radiusInSigmas;
        const float edge = exp(exponent);
        color = pointColor;
        // Shift and scale the kernel to reach zero at the cutoff.
        alpha = 0.85 * (exp(exponent * radiusSquared) - edge) / (1.0 - edge);
    } else {
        color = pointColor;
        alpha = 1.0 - smoothstep(0.52, 1.0, length(shapeCoord));
    }
    outColor = vec4(pc.srgbOutput == 0u ? linearToSrgb(color) : color, alpha);
}
