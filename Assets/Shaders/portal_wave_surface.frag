#version 450

#include "portal_wave_mask.glsl"

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outputColor;

layout(set = 0, binding = 0) uniform sampler2D sceneDepth;
layout(set = 0, binding = 1) uniform sampler2D waveCells;
layout(set = 0, binding = 3) uniform sampler2D sceneColor;

layout(push_constant) uniform PortalWave {
    mat4 worldFromClip;
    vec4 originRadius;
    vec4 shape;
    vec4 clipPlane;
    vec4 viewport;
} wave;

void main() {
    vec2 mask = portalWaveMask(uv, sceneDepth, waveCells, wave.worldFromClip,
        wave.originRadius, wave.shape.xyz, wave.clipPlane, ivec2(wave.viewport.xy)) * wave.shape.y;
    vec4 color = texelFetch(sceneColor, ivec2(gl_FragCoord.xy), 0);
    // Main-view wave accents are applied after exposure. The portal is
    // still HDR here, so convert the added light back to scene units.
    float exposure = max(wave.shape.w, 0.01);
    vec3 exposed = color.rgb * exposure;
    outputColor = vec4(applyPortalWaveColor(exposed, mask) / exposure, color.a);
}
