#version 450

layout(location = 0) out vec4 outColor;
layout(std430, set = 0, binding = 2) readonly buffer OutputData { uint pixels[]; };
layout(push_constant) uniform Camera { mat4 inverseViewProjection; vec4 eye; uvec4 info; } pc;

void main() {
    uvec2 xy = uvec2(gl_FragCoord.xy);
    outColor = unpackUnorm4x8(pixels[xy.y * pc.info.x + xy.x]);
}
