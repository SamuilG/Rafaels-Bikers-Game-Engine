#version 450
#extension GL_GOOGLE_include_directive : require
#include "ssgi_common.glsl"

layout(set = 0, binding = 6) uniform sampler2D temporalIndirect;
layout(set = 0, binding = 7) uniform sampler2D geometryGuide;
layout(location = 0) out vec4 filtered;

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    ivec2 size = textureSize(temporalIndirect, 0);
    vec4 center = texelFetch(geometryGuide, pixel, 0);
    filtered = vec4(0.0);
    if (center.w <= 0.0) return;
    float total = 0.0;
    for (int y = -1; y <= 1; ++y) for (int x = -1; x <= 1; ++x) {
        ivec2 tap = clamp(pixel + ivec2(x, y), ivec2(0), size - 1);
        float weight = guideWeight(center, texelFetch(geometryGuide, tap, 0)) /
            (1.0 + float(x * x + y * y));
        filtered += texelFetch(temporalIndirect, tap, 0) * weight;
        total += weight;
    }
    filtered /= max(total, 1e-5);
}
