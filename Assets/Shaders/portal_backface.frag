#version 450

#include "portal_aperture.glsl"

layout(set = 1, binding = 0) uniform sampler2D uSceneColor;

layout(location = 0) in vec2 surfaceUv;
layout(location = 1) in vec3 viewPosition;
layout(location = 2) flat in vec3 viewRight;
layout(location = 3) flat in vec3 viewUp;
layout(location = 4) flat in vec3 viewNormal;
layout(location = 5) flat in float surfaceAspect;
layout(location = 6) in float clipDistance;
layout(location = 7) flat in vec2 facetSeed;
layout(location = 0) out vec4 outColor;

layout(push_constant) uniform PortalBackface {
    mat4 transform;
    vec4 portalParams;
    vec4 clipPlane;
    vec4 viewport;
} pc;

void main() {
    if (clipDistance < 0.0) discard;

    float time = pc.portalParams.x;
    float phase = pc.portalParams.y;
    vec2 uv = PortalApertureUv(surfaceUv, surfaceAspect);
    PortalAperture aperture = SamplePortalAperture(uv, time, phase);
    if (aperture.coverage <= 0.42) discard;

    vec2 slope = vec2(PortalHash(facetSeed), PortalHash(facetSeed + 2.93)) - 0.5;
    vec2 swingRate = mix(vec2(0.27), vec2(0.65),
        vec2(PortalHash(facetSeed + 3.11), PortalHash(facetSeed + 6.19)));
    slope = slope * 1.06 + 0.075 * sin(slope * 6.283185 + swingRate * time);
    vec3 ray = normalize(viewPosition);
    vec3 normal = normalize(viewNormal + viewRight * slope.x + viewUp * slope.y);
    vec3 transmitted = refract(ray, faceforward(normal, ray, viewNormal), 1.0 / 1.46);

    vec2 imageSize = vec2(textureSize(uSceneColor, 0));
    vec2 extent = pc.viewport.xy;
    vec2 pixel = 0.5 / extent;
    vec2 screenUv = gl_FragCoord.xy / extent;
    vec2 bend = (transmitted - ray).xy * vec2(extent.y / extent.x, -1.0) * 0.095;
    vec2 scale = extent / imageSize;
    vec3 scene = vec3(
        textureLod(uSceneColor, scale * clamp(screenUv + bend * 0.90, pixel, 1.0 - pixel), 0.0).r,
        textureLod(uSceneColor, scale * clamp(screenUv + bend, pixel, 1.0 - pixel), 0.0).g,
        textureLod(uSceneColor, scale * clamp(screenUv + bend * 1.10, pixel, 1.0 - pixel), 0.0).b
    );

    float rim = smoothstep(aperture.fadeStart - 0.19, aperture.fadeStart + 0.01, aperture.radius);
    float thickness = mix(0.16, 0.28, PortalHash(facetSeed + 6.83)) + 0.12 * rim;
    vec3 color = mix(scene * vec3(0.89, 0.97, 1.0), vec3(0.075, 0.14, 0.20), thickness);
    float opacity = mix(0.68, 0.96, smoothstep(0.42, 0.88, aperture.coverage));
    outColor = vec4(color, opacity);
}
