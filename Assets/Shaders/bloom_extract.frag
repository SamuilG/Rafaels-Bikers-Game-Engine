#version 450
#extension GL_GOOGLE_include_directive : require
#include "pbr_bloom.glsl"
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 brightColor;
layout(set = 0, binding = 5) uniform sampler2D sceneColor;
layout(set = 0, binding = 4) uniform sampler2D reactiveMask;
void main() {
    // Portal and transparent draws keep their authored, current-frame Bloom.
    // The pipeline preserves the existing coverage/portal marker in alpha.
    if (texture(reactiveMask, uv).r > 0.5) discard;
    brightColor = vec4(pbrBloom(texture(sceneColor, uv).rgb), 1.0);
}
