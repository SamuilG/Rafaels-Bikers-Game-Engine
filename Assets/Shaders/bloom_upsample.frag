#version 450

layout(location = 0) in vec2 uv;
layout(set = 0, binding = 0) uniform sampler2D detailLevel;
layout(set = 0, binding = 1) uniform sampler2D coarseLevel;
layout(push_constant) uniform Upsample { float spread; } pc;
layout(location = 0) out vec4 bloom;

void main() {
    vec2 step = 1.0 / vec2(textureSize(coarseLevel, 0));
    vec3 center = textureLod(coarseLevel, uv, 0).rgb;
    vec3 edges = textureLod(coarseLevel, uv + step * vec2(-1, 0), 0).rgb
        + textureLod(coarseLevel, uv + step * vec2(1, 0), 0).rgb
        + textureLod(coarseLevel, uv + step * vec2(0, -1), 0).rgb
        + textureLod(coarseLevel, uv + step * vec2(0, 1), 0).rgb;
    vec3 corners = textureLod(coarseLevel, uv + step * vec2(-1, -1), 0).rgb
        + textureLod(coarseLevel, uv + step * vec2(1, -1), 0).rgb
        + textureLod(coarseLevel, uv + step * vec2(-1, 1), 0).rgb
        + textureLod(coarseLevel, uv + step * vec2(1, 1), 0).rgb;
    vec3 tent = (4.0 * center + 2.0 * edges + corners) / 16.0;
    vec3 detail = texelFetch(detailLevel, ivec2(gl_FragCoord.xy), 0).rgb;
    // A blend keeps the same flat-field gain as the number of levels changes.
    bloom = vec4(mix(detail, tent, pc.spread), 1.0);
}
