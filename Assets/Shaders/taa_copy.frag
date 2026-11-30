#version 450
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 1) uniform sampler2D history;
void main() { color = vec4(texelFetch(history, ivec2(gl_FragCoord.xy), 0).rgb, 1.0); }
