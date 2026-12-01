#version 450

layout(location = 0) in vec2 uv;
layout(set = 0, binding = 0) uniform sampler2D sourceLevel;
layout(location = 0) out vec4 bloom;

void main() {
    vec2 step = 1.0 / vec2(textureSize(sourceLevel, 0));
    vec3 center = textureLod(sourceLevel, uv, 0).rgb;
    vec3 outerEdges = textureLod(sourceLevel, uv + step * vec2(-2, 0), 0).rgb
        + textureLod(sourceLevel, uv + step * vec2(2, 0), 0).rgb
        + textureLod(sourceLevel, uv + step * vec2(0, -2), 0).rgb
        + textureLod(sourceLevel, uv + step * vec2(0, 2), 0).rgb;
    vec3 outerCorners = textureLod(sourceLevel, uv + step * vec2(-2, -2), 0).rgb
        + textureLod(sourceLevel, uv + step * vec2(2, -2), 0).rgb
        + textureLod(sourceLevel, uv + step * vec2(-2, 2), 0).rgb
        + textureLod(sourceLevel, uv + step * vec2(2, 2), 0).rgb;
    vec3 innerCorners = textureLod(sourceLevel, uv + step * vec2(-1, -1), 0).rgb
        + textureLod(sourceLevel, uv + step * vec2(1, -1), 0).rgb
        + textureLod(sourceLevel, uv + step * vec2(-1, 1), 0).rgb
        + textureLod(sourceLevel, uv + step * vec2(1, 1), 0).rgb;
    bloom = vec4((4.0 * center + 2.0 * outerEdges + outerCorners + 4.0 * innerCorners) / 32.0, 1.0);
}
