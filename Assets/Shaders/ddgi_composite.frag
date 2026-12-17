#version 450
#extension GL_GOOGLE_include_directive : require
#include "ddgi_common.glsl"
#include "pbr_common.glsl"
#include "environment.glsl"
#include "deferred_screen_effects.glsl"

#include "ddgi_sampling.glsl"
#include "ddgi_receivers.glsl"
layout(std430, set = 0, binding = 2) readonly buffer ReceiverData { uvec4 receivers[]; };
layout(set = 0, binding = 7) uniform samplerCube irradianceMap;
layout(set = 0, binding = 8) uniform sampler2D depthMap;
layout(set = 0, binding = 9) uniform sampler2D normals;
layout(set = 0, binding = 10) uniform sampler2D maskMap;
layout(set = 0, binding = 11) uniform sampler2D albedo;
layout(set = 0, binding = 12) uniform sampler2D emission;
layout(set = 0, binding = 13) uniform sampler2D sceneColor;
layout(set = 0, binding = 14) uniform sampler2D ssr;
layout(set = 0, binding = 15) uniform sampler2D ssao;
layout(set = 0, binding = 16) uniform sampler2D gMaterial;
layout(location = 0) out vec4 color;

// Reconstruct irradiance before applying full-resolution albedo and material
// response. Reject silhouettes and differently oriented surfaces.
vec3 emitterLight(ivec2 pixel, float invDepth, vec3 n) {
    int stepSize = int(pc.flags.z);
    ivec2 size = textureSize(depthMap, 0);
    ReceiverRows rows = receiverRows(float(size.y), stepSize);
    float row = receiverIndexY(rows, float(pixel.y));
    vec4 sum = vec4(0);
    for (int y = 0; y < 2; ++y) {
        int iy = clamp(int(floor(row)) + y, 0, (size.y - 1) / stepSize);
        int sx = receiverStepX(rows, iy, stepSize);
        float col = float(pixel.x - sx / 2) / float(sx);
        for (int x = 0; x < 2; ++x) {
            int ix = clamp(int(floor(col)) + x, 0, (size.x - 1) / sx);
            uvec4 s = receivers[iy * int(pc.flags.w) + ix];
            float dz = abs(uintBitsToFloat(s.z) - invDepth);
            float angle = dot(n, unpackSnorm4x8(s.w).xyz);
            vec2 w = 1.0 - abs(vec2(x,y) - fract(vec2(col, row)));
            float weight = w.x * w.y * smoothstep(0.4, 0.95, angle)
                * (1.0 - smoothstep(0.01, 0.05, dz / max(invDepth, 1e-6)));
            sum += readIrradiance(s.xy) * weight;
        }
    }
    return sum.rgb / max(sum.w, 0.05);
}

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    color = texelFetch(sceneColor, pixel, 0);
    bool isolated = pc.flags.x != 0u;
    if (texelFetch(maskMap, pixel, 0).a > 1.5 || (pc.flags.y != 0u && color.a < 0.0001)) {
        if (isolated) color.rgb = vec3(0);
        return;
    }
    vec3 indirect = vec3(0);
    vec3 skyIndirect = vec3(0);
    float visibility = 0.0;
    vec4 normalRoughness = texelFetch(normals, pixel, 0);
    vec3 n = normalRoughness.xyz;
    float z = texelFetch(depthMap, pixel, 0).r;
    if (z < 1.0 && dot(n,n) > 0.25 && (grid.settings.w > 0.0 || traceSky())) {
        vec2 uv = gl_FragCoord.xy / vec2(textureSize(depthMap, 0));
        vec4 p = pc.inverseVP * vec4(uv * 2.0 - 1.0, receiverDepth(z), 1.0);
        vec3 world = p.xyz / p.w;
        n = normalize(n);
        vec4 base = texelFetch(albedo, pixel, 0);
        vec4 surface = texelFetch(gMaterial, pixel, 0);
        vec3 diffuse = base.rgb;
        // Layered receivers have already evaluated their diffuse response.
        vec3 skyResponse = base.rgb;
        if (surface.r >= 0.0) {
            float metal = texelFetch(emission, pixel, 0).a;
            vec4 fresnel = pbrFresnelTerms(base.rgb, metal, pbrUnpackDielectric(surface.gba));
            diffuse *= (1.0 - metal) * clamp(1.0 - fresnel.rgb, 0.0, 1.0);
            if (traceSky()) {
                float NoV = clamp(dot(n, normalize(grid.eye.xyz - world)), 0.0001, 1.0);
                skyResponse *= pbrDiffuseIblWeight(fresnel, metal, normalRoughness.a, NoV) * surface.r;
            }
        } else if (traceSky()) {
            skyResponse *= normalRoughness.a;
        }
        vec4 sky;
        float coverage;
        vec3 towardEye = vec3(0);
        if (grid.eye.w > 0.0) {
            vec3 toCamera = grid.eye.xyz - world;
            float distanceSquared = dot(toCamera, toCamera);
            if (distanceSquared > 1e-12) towardEye = toCamera * inversesqrt(distanceSquared);
        }
        vec3 local = gatherIrradiance(world, n, towardEye, true, sky, coverage);
        if (pc.flags.z != 0u) local += emitterLight(pixel, p.w, n);
        indirect = local * diffuse * base.a * grid.settings.w;
        if (traceSky()) {
            // Keep the first sweep on IBL. A per-corner hand-off alone leaves
            // dark islands at the first few probes the scheduler happens to visit.
            float progress = float(grid.work.z) + float(grid.work.x + grid.revision.z) / float(gridSize());
            float weight = grid.sky.x * coverage * smoothstep(1.0, 2.0, progress);
            vec3 gain = skyResponse * base.a * grid.environment.x * grid.environment.y;
            skyIndirect = sky.rgb * (grid.sky.y * weight) * gain;
            visibility = sky.a * coverage;
            // The fallback is the remainder of the same diffuse lobe. Never
            // substitute IBL simply because a covered surface has zero light.
            if (!isolated && weight < 1.0) {
                vec3 direction = environmentDirection(n, grid.environment.w);
                vec3 fallback = environmentColor(textureLod(irradianceMap, direction, 0.0).rgb, grid.tint);
                color.rgb += fallback * gain * (1.0 - weight);
            }
        }
    }
    vec3 hdr = indirect + skyIndirect;
    if (!isolated) {
        hdr = indirect + applyDeferredScreenEffects(color.rgb + skyIndirect,
            texelFetch(ssr, pixel, 0).rgb, texelFetch(ssao, pixel, 0).r);
    } else if (pc.flags.x == 2u) hdr = skyIndirect;
    else if (pc.flags.x == 3u) hdr = vec3(visibility);
    color.rgb = clamp(hdr, 0.0, 65504.0);
}
