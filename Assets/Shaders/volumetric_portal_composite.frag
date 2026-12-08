#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_scalar_block_layout : require
#include "pbr_scene.glsl"
#include "volumetric_common.glsl"

layout(set = 1, binding = 2) uniform sampler2D integratedVolume;
layout(location = 0) out vec4 volume;

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    ivec2 fullSize = textureSize(sceneDepth, 0);
    float distance = volumeRayLength(volumeRay(pixel, fullSize, uScene.portalClipPlane));
    if (distance <= 0.0) discard;
    vec3 scattering = upsampleScattering(integratedVolume, pixel, fullSize, distance, volumeStride());
    // RGB blending computes S + T * the existing scene while preserving its alpha.
    volume = vec4(scattering, volumeTransmittance(distance));
}
