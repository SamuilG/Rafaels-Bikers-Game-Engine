#version 450
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(set = 2, binding = 1) uniform sampler2D contactMask;
void main() {
    float occlusion = textureLod(contactMask, uv, 0.0).r;
    color = vec4(vec3(occlusion), 1.0);
}
