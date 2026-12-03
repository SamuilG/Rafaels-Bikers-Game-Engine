#version 450
layout(location = 0) in vec2 uv;
layout(location = 0) out float reactive;
layout(set = 0, binding = 3) uniform sampler2D bright;
layout(push_constant) uniform Parameters { float forceReactive; } pc;
void main() {
    reactive = max(pc.forceReactive, texelFetch(bright, ivec2(gl_FragCoord.xy), 0).a > 1.5 ? 1.0 : 0.0);
}
