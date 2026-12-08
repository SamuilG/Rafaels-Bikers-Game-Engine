#version 450

#include "portal_aperture.glsl"

layout(location = 0) in vec2 vTexCoord;
layout(location = 1) in vec3 vWorldNormal;
layout(location = 2) in float vSurfaceAspect;
layout(location = 3) in float vLocalNormalZ;

layout(location = 0) out vec4 oColor;
layout(location = 1) out vec4 oSceneMask;
layout(location = 2) out vec4 oNormal;

layout(set = 1, binding = 0) uniform sampler2D uPortalViewTexture;
layout(set = 1, binding = 1) uniform sampler2D uPortalViewMask;

layout(push_constant) uniform PushConstants {
    mat4 transform;
    vec4 portalParams;
    vec4 viewExtents; // destination size, valid source size in texels
} pc;

void main() {
    if (abs(vLocalNormalZ) < 0.5) {
        discard;
    }

    PortalAperture aperture = SamplePortalAperture(PortalApertureUv(vTexCoord, vSurfaceAspect),
        pc.portalParams.x, pc.portalParams.y);
    if (aperture.coverage <= 0.42) {
        discard;
    }

    vec2 viewSize = vec2(textureSize(uPortalViewTexture, 0));
    vec2 projectedPixel = gl_FragCoord.xy * pc.viewExtents.zw / pc.viewExtents.xy;
    vec2 projectedUv = clamp(projectedPixel, vec2(0.5), pc.viewExtents.zw - 0.5) / viewSize;
    vec3 portalView = texture(uPortalViewTexture, projectedUv).rgb;

    float innerVignette = 1.0 - smoothstep(0.55, portalRadius, aperture.radius);
    float edgeTint = smoothstep(aperture.fadeStart - 0.04, aperture.outerRadius, aperture.radius);
    vec3 color = portalView * mix(0.92, 1.03, innerVignette);
    color = mix(color, color * vec3(0.82, 0.96, 1.08), edgeTint * 0.18);

    oColor = vec4(color, 1.0);
    // Pass the remote surface's Bloom eligibility to the main viewport.
    oSceneMask = vec4(texture(uPortalViewMask, projectedUv).r, 0.0, 0.0, 2.0);
    oNormal = vec4(normalize(vWorldNormal), 1.0);
}
