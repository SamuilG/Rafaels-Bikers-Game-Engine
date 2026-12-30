#version 450
#extension GL_GOOGLE_include_directive : require
#include "ddgi_common.glsl"
#include "local_shadow_common.glsl"
#include "pbr_common.glsl"
#include "environment.glsl"
#include "deferred_screen_effects.glsl"

#include "ddgi_sampling.glsl"
#include "ddgi_surface.glsl"
#include "ddgi_receivers.glsl"
layout(std430, set = 0, binding = 2) readonly buffer ReceiverData { uvec4 receivers[]; };
layout(set = 0, binding = 7) uniform samplerCube irradianceMap;
layout(set = 0, binding = 8) uniform sampler2D depthMap;
layout(set = 0, binding = 9) uniform sampler2D normals;
layout(set = 0, binding = 10) uniform sampler2D maskMap;
layout(set = 0, binding = 11) uniform sampler2D albedo;
layout(set = 0, binding = 12) uniform sampler2D emission;
layout(set = 0, binding = 13) uniform sampler2D sceneColor;
layout(set = 0, binding = 14) uniform sampler2D ssao;
layout(set = 0, binding = 15) uniform sampler2D gMaterial;
layout(location = 0) out vec4 color;

// Reconstruct irradiance before applying full-resolution albedo and material
// response. Reject silhouettes and differently oriented surfaces.
vec3 unpackEmitterSignal(uint v) {
    return vec3(uvec3(v,v>>9u,v>>18u)&511u)*exp2(float(v>>27u)-24.0);
}

vec3 emitterLight(ivec2 pixel, float invDepth, vec3 n, vec3 world, vec4 fresnel,
                  float roughness, out vec3 highlights) {
    highlights = vec3(0);
    // Never feed a view-dependent highlight into the screen GI bounce source.
    bool glossy = (grid.revision.y & 1024u) != 0u && grid.work.y != 0u && pc.flags.x == 0u && roughness >= 0.0;
    int stepSize = int(pc.flags.z);
    ivec2 size = textureSize(depthMap, 0);
    ReceiverRows rows = receiverRows(float(size.y), stepSize);
    float row = receiverIndexY(rows, float(pixel.y));
    // A layered surface encodes its combined, view-dependent reflection
    // response. Use it on both lobes without applying Fresnel twice.
    vec3 grazing = fresnel.a < 0.0 ? fresnel.rgb : vec3(fresnel.a);
    // Near the horizon, even adjacent pixels on a single road can differ
    // by more than 5% in depth. Predict reciprocal depth on the receiver
    // plane, retaining the discontinuity test across parallel surfaces.
    vec2 slope = vec2(0);
    if ((grid.revision.y & (512u | 1024u)) != 0u) {
        float plane = dot(world - grid.eye.xyz,n);
        if (abs(plane) > .02) {
            vec3 dx = pc.inverseVP[0].xyz - grid.eye.xyz * pc.inverseVP[0].w;
            vec3 dy = pc.inverseVP[1].xyz - grid.eye.xyz * pc.inverseVP[1].w;
            slope = vec2(dot(dx,n),dot(dy,n)) * (2.0 / plane) / vec2(size);
        }
    }
    vec4 sum = vec4(0);
    for (int y = 0; y < 2; ++y) {
        int iy = clamp(int(floor(row)) + y, 0, (size.y - 1) / stepSize);
        int sx = receiverStepX(rows, iy, stepSize);
        float col = float(pixel.x - sx / 2) / float(sx);
        float py = clamp(receiverPixelY(rows,float(iy)),0.0,float(size.y-1));
        for (int x = 0; x < 2; ++x) {
            int ix = clamp(int(floor(col)) + x, 0, (size.x - 1) / sx);
            uint index = uint(iy) * pc.flags.w + uint(ix);
            uvec4 s = receivers[index];
            vec2 tap = vec2(min(ix*sx + sx/2, size.x-1),py);
            float expected = invDepth + clamp(dot(tap-vec2(pixel),slope),-.25*invDepth,.25*invDepth);
            float dz = abs(uintBitsToFloat(s.z) - expected);
            float angle = dot(n, unpackSnorm4x8(s.w).xyz);
            vec2 w = 1.0 - abs(vec2(x,y) - fract(vec2(col, row)));
            float weight = w.x * w.y * smoothstep(0.4, 0.95, angle)
                * (1.0 - smoothstep(0.01, 0.05, dz / max(invDepth, 1e-6)));
            sum += readIrradiance(s.xy) * weight;
            if (glossy && weight > 0.0 && s.w != 0u) {
                uvec4 gloss = receivers[grid.work.y+index];
                float edge = abs(unpackHalf2x16(gloss.z).y-roughness);
                float support = (1.0-smoothstep(.05,.25,edge))*smoothstep(.80,.995,angle);
                highlights += (unpackEmitterSignal(gloss.x)*fresnel.rgb +
                    unpackEmitterSignal(gloss.y)*grazing) * (weight*support);
            }
        }
    }
    if (glossy) highlights *= grid.fine.x / max(sum.w,0.05);
    return sum.rgb / max(sum.w, 0.05);
}

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    color = texelFetch(sceneColor, pixel, 0);
    bool direct = (grid.revision.y & 256u) != 0u;
    bool isolated = direct || pc.flags.x != 0u;
    if (texelFetch(maskMap, pixel, 0).a > 1.5 || (pc.flags.y != 0u && color.a < 0.0001)) {
        if (isolated) color.rgb = vec3(0);
        return;
    }
    if (direct && (grid.revision.y & 4096u) != 0u && pc.flags.x == 0u) {
        // Green = clear light, red = occluded, black = no local RT test.
        vec2 data = texelFetch(maskMap,pixel,0).gb;
        float tested = 0.0, visible = 0.0;
        for (uint i = 0u; i < 4u; ++i) {
            float value = readLocalVisibility(data,1u << i);
            if (value < 0.0) continue;
            visible += value;
            tested += 1.0;
        }
        color = vec4(vec3(tested-visible,visible,0.0) / max(1.0,tested),0.0);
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
        vec4 fresnel = vec4(0);
        vec3 highlights;
        // Layered receivers have already evaluated their diffuse response.
        vec3 iblResponse = base.rgb;
        float ao = surface.r;
        if (surface.r >= 0.0) {
            float metal = texelFetch(emission, pixel, 0).a;
            fresnel = pbrFresnelTerms(base.rgb, metal, pbrUnpackDielectric(surface.gba));
            diffuse = ddgiDiffuse(base.rgb, metal, fresnel);
            if (traceSky() && !unifiedLighting()) {
                float NoV = clamp(dot(n, normalize(grid.eye.xyz - world)), 0.0001, 1.0);
                iblResponse *= pbrDiffuseIblWeight(fresnel, metal, normalRoughness.a, NoV);
            }
        } else if (traceSky()) {
            ao = normalRoughness.a;
        }
        // RGB additive blend into the lit HDR buffer. No probe fetch,
        // sky replacement or GI gain is involved in this path.
        if (direct) {
            float roughness = surface.r < 0.0 ? -1.0 : normalRoughness.a;
            if (surface.r <= -1.0 && (grid.revision.y & 1024u) != 0u && grid.work.y != 0u && pc.flags.x == 0u) {
                // As in SSR, (-1,0) is reserved for scattering profiles.
                vec3 response = pbrUnpackRgb4(texelFetch(emission,pixel,0).a);
                fresnel = vec4(response*response,-1.0);
                roughness = -surface.r-1.0;
            }
            vec3 local = emitterLight(pixel,p.w,n,world,fresnel,roughness,highlights);
            color = vec4((local * diffuse + highlights) * base.a * grid.settings.w, 0.0);
            return;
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
        if (pc.flags.x == 4u) {
            color.rgb = giGainView(grid.settings.w, grid.environment.x * grid.environment.y,
                ddgiSkyWeight(coverage));
            return;
        }
        if (pc.flags.z != 0u) local += emitterLight(pixel,p.w,n,world,fresnel,-1.0,highlights);
        indirect = local * diffuse * base.a * grid.settings.w;
        if (traceSky()) {
            vec3 fallback;
            skyIndirect = ddgiDiffuseSky(n, sky, coverage, diffuse, iblResponse, base.a * ao,
                irradianceMap, isolated, fallback);
            visibility = sky.a * coverage;
            if (isolated) skyIndirect += fallback;
            else color.rgb += fallback;
        }
    }
    vec3 hdr = indirect + skyIndirect;
    if (!isolated) {
        hdr = indirect + composeGiSky(color.rgb, skyIndirect, visibility,
            texelFetch(ssao, pixel, 0).r, unifiedLighting());
    } else if (pc.flags.x == 2u) hdr = skyIndirect;
    else if (pc.flags.x == 3u) hdr = vec3(visibility);
    color.rgb = clamp(hdr, 0.0, 65504.0);
}
