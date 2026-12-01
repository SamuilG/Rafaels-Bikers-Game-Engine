#version 450
#extension GL_GOOGLE_include_directive : require
#include "deferred_screen_effects.glsl"
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) uniform sampler2D sceneColor;
layout(set = 0, binding = 1) uniform sampler2D ssr;
layout(set = 0, binding = 2) uniform sampler2D ssao;
layout(set = 0, binding = 3) uniform sampler2D bright;
layout(push_constant) uniform Parameters { float editorBackdrop; } pc;
void main() {
    color = texture(sceneColor, uv);
    // A portal already contains lighting from another camera. Its surface depth
    // and normal cannot describe that remote scene to the main camera's SSR/AO.
    if (texture(bright, uv).a > 1.5) return;
    float coverage = pc.editorBackdrop > 0.5 ? clamp(color.a, 0.0, 1.0) : 1.0;
    if (coverage < 0.0001) return;
    color.rgb = applyDeferredScreenEffects(color.rgb, texture(ssr, uv).rgb, texture(ssao, uv).r);
}
