#version 450
#extension GL_GOOGLE_include_directive : require
#include "ssgi_common.glsl"
#include "pbr_common.glsl"
#include "deferred_screen_effects.glsl"

layout(set = 0, binding = 7) uniform sampler2D geometryGuide;
layout(set = 0, binding = 8) uniform sampler2D filteredIndirect;
layout(set = 0, binding = 9) uniform sampler2D albedo;
layout(set = 0, binding = 10) uniform sampler2D emissiveMetallic;
layout(set = 0, binding = 11) uniform sampler2D sceneColor;
layout(set = 0, binding = 12) uniform sampler2D ssr;
layout(set = 0, binding = 13) uniform sampler2D ssao;
layout(set = 0, binding = 14) uniform sampler2D gMaterial;
layout(location = 0) out vec4 color;

vec4 upsample(ivec2 pixel, vec4 center) {
    ivec2 size = textureSize(filteredIndirect, 0);
    vec2 grid = ssgiHalfGrid(vec2(pixel));
    ivec2 origin = ivec2(floor(grid));
    vec2 fraction = fract(grid);
    vec4 sum = vec4(0.0);
    float total = 0.0;
    for (int y = 0; y <= 1; ++y) for (int x = 0; x <= 1; ++x) {
        ivec2 tap = clamp(origin + ivec2(x, y), ivec2(0), size - 1);
        vec2 bilinear = mix(1.0 - fraction, fraction, vec2(x, y));
        float weight = bilinear.x * bilinear.y * guideWeight(center, texelFetch(geometryGuide, tap, 0));
        sum += texelFetch(filteredIndirect, tap, 0) * weight;
        total += weight;
    }
    return sum / max(total, 0.05);
}

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    color = texelFetch(sceneColor, pixel, 0);
    bool indirectOnly = (ssgi.flags & 4u) != 0u;
    if (texelFetch(ssgiBright, pixel, 0).a > 1.5) {
        if (indirectOnly) color.rgb = vec3(0.0);
        return;
    }
    if (rcDebugView() != 0) {
        color.rgb = texelFetch(filteredIndirect, pixel / 2, 0).rgb;
        return;
    }
    vec3 bounced = vec3(0.0);
    vec4 center = surfaceGuide(pixel);
    if (center.w > 0.0 && ssgi.strength > 0.0) {
        vec4 material = texelFetch(albedo, pixel, 0);
        float metal = texelFetch(emissiveMetallic, pixel, 0).a;
        vec4 surface = texelFetch(gMaterial, pixel, 0);
        vec3 diffuseResponse = material.rgb;
        if (surface.r >= 0.0) {
            vec3 f0 = pbrFresnelTerms(material.rgb, metal, pbrUnpackDielectric(surface.gba)).rgb;
            diffuseResponse *= (1.0 - metal) * clamp(1.0 - f0, 0.0, 1.0);
        }
        if (any(greaterThan(diffuseResponse, vec3(0.0))))
            bounced = diffuseResponse * upsample(pixel, center).rgb * ssgi.strength * material.a;
    }
    if (indirectOnly) {
        color.rgb = clamp(bounced, vec3(0.0), vec3(65504.0));
        return;
    }

    float coverage = (ssgi.flags & 2u) != 0u ? clamp(color.a, 0.0, 1.0) : 1.0;
    if (coverage < 0.0001) return;
    // Keep the same base as Deferred HDR composition. The switch only adds the
    // diffuse bounce, which already accounts for local visibility.
    float ao = texelFetch(ssao, pixel, 0).r;
    vec3 hdr = applyDeferredScreenEffects(color.rgb, texelFetch(ssr, pixel, 0).rgb, ao);
    color.rgb = clamp(hdr + bounced, vec3(0.0), vec3(65504.0));
}
