#version 460
#extension GL_GOOGLE_include_directive : require
#include "tonemap.glsl"

layout(location = 0) noperspective in vec2 shapeCoord;
layout(location = 1) flat in vec3 pointColor;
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
    } else {
        color = pointColor;
        alpha = 1.0 - smoothstep(0.52, 1.0, length(shapeCoord));
    }
    outColor = vec4(pc.srgbOutput == 0u ? linearToSrgb(color) : color, alpha);
}
