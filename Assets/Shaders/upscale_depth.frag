#version 450

layout(location = 0) in vec2 uv;
layout(set = 0, binding = 0) uniform sampler2D sceneDepth;
layout(push_constant) uniform DepthUpscale { vec2 jitter; } params;

void main() {
    vec2 sampleUv = uv + params.jitter / vec2(textureSize(sceneDepth, 0));
    gl_FragDepth = texture(sceneDepth, sampleUv).r;
}
