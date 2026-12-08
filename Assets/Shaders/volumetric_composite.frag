#version 450
#extension GL_GOOGLE_include_directive : require
#include "volumetric_common.glsl"

layout(set = 1, binding = 1) uniform sampler2D sceneColor;
layout(set = 1, binding = 2) uniform sampler2D integratedVolume;
layout(location = 0) out vec4 color;

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    ivec2 fullSize = textureSize(sceneDepth, 0);
    color = texelFetch(sceneColor, pixel, 0);
    float coverage = fog.controls.y > 0.5 ? clamp(color.a, 0.0, 1.0) : 1.0;
    if (coverage <= 0.0) return;

    float distance = volumeRayLength(volumeRay(pixel, fullSize, vec4(0.0)));
    vec3 scattering = upsampleScattering(integratedVolume, pixel, fullSize, distance, volumeStride());
    color.rgb = min(color.rgb * volumeTransmittance(distance) + scattering * coverage, vec3(kHalfFloatMax));
}
