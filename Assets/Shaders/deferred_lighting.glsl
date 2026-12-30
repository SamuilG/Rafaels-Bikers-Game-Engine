#include "pbr_common.glsl"
#include "environment.glsl"
#include "pbr_scene.glsl"
const float PI = 3.14159265359;
vec3 v2fPos;
#define PBR_DEFERRED_LIGHTING
#ifdef PBR_CONTACT_SHADOWS
float contactVisibility;
#endif
layout(set = 1, binding = 4) uniform sampler2D gDepth;
layout(push_constant) uniform DeferredParameters {
    mat4 inverseViewProjection;
    vec4 clearColor;
#ifdef PBR_LOCAL_VISIBILITY
    uvec4 local; // sparse scene slots, camera limit (float bits), cutout table address
#endif
} pc;

#ifdef PBR_LOCAL_VISIBILITY
#include "local_visibility.glsl"
#endif
#include "pbr_lighting.glsl"
layout(location = 0) out vec4 oColor;
layout(location = 1) out vec4 oSceneMask;
#ifdef PBR_GI_SOURCE
layout(location = 2) out vec4 oGiSource;
#endif
layout(set = 1, binding = 0) uniform sampler2D gAlbedo;
layout(set = 1, binding = 1) uniform sampler2D gNormal;
layout(set = 1, binding = 2) uniform sampler2D gEmissive;
layout(set = 1, binding = 3) uniform sampler2D gMaterial;
#ifdef PBR_CONTACT_SHADOWS
#include "contact_shadow_resolve.glsl"
#endif
// Gather diffuse radiance only. Preserve the receiver's specular highlights,
// emission and coverage. Matching diffusion profiles and a world-space
// distance test stop the filter at nearby silhouettes and separate surfaces.
vec3 diffuseProfile(ivec2 center, vec3 N, vec4 data, float code) {
    ivec2 size = textureSize(gDepth, 0);
    float pixels = min(-data.r * float(size.y), 40.0);
    if (pixels < 0.75) return data.gba;
    vec3 strength = pbrUnpackRgb4(code);
    strength *= strength;
    float viewDepth = abs((uScene.camera * vec4(v2fPos,1.0)).z);
    float worldRadius = 2.0 * pixels * viewDepth / max(1e-5, float(size.y)*abs(uScene.projection[1][1]));
    vec3 sum = data.gba;
    vec3 weights = vec3(1.0);
    // A deterministic spiral. Denser rings at the center resolve the narrow
    // green/blue profiles without introducing temporal noise.
    for (int i=0; i<20; ++i) {
        float t = (float(i) + 0.5) / 20.0;
        float angle = float(i) * 2.39996323;
        ivec2 q = center + ivec2(round(pixels * t * vec2(cos(angle),sin(angle))));
        if (q == center || any(lessThan(q,ivec2(0))) || any(greaterThanEqual(q,size))) continue;
        vec4 neighbor = texelFetch(gMaterial,q,0);
        if (neighbor.r >= 0.0 || neighbor.r <= -1.0 || abs(neighbor.r-data.r) > -0.25*data.r ||
            texelFetch(gEmissive,q,0).a != code) continue;
        vec3 nq = texelFetch(gNormal,q,0).xyz;
        float facing = smoothstep(0.45,0.97,dot(nq,N));
        if (facing <= 0.0) continue;
        vec2 uv = (vec2(q)+0.5)/vec2(size);
        vec4 h = pc.inverseViewProjection * vec4(uv*2.0-1.0,texelFetch(gDepth,q,0).r,1.0);
        vec3 delta = (h.xyz/h.w - v2fPos) / max(1e-6, worldRadius);
        float r2 = dot(delta, delta);
        if (r2 > 1.25 || abs(dot(N,delta)) > 0.32) continue;
        vec3 width = 0.12 + 0.38 * strength;
        vec3 w = facing * exp(-0.5 * r2 / (width * width));
        weights += w;
        sum += neighbor.gba * w;
    }
    return mix(data.gba, sum/weights, strength);
}
void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec4 normal = texelFetch(gNormal, pixel, 0);
    if (dot(normal.xyz, normal.xyz) < 0.25) {
        oColor = pc.clearColor;
        oSceneMask = vec4(0.0, 0.0, 0.0, 1.0);
#ifdef PBR_GI_SOURCE
        oGiSource = vec4(0.0);
#endif
        return;
    }
    vec4 albedo = texelFetch(gAlbedo, pixel, 0);
    vec4 emission = texelFetch(gEmissive, pixel, 0);
    vec4 material = texelFetch(gMaterial, pixel, 0);
    float depth = texelFetch(gDepth, pixel, 0).r;
    vec2 uv = (vec2(pixel) + 0.5) / vec2(textureSize(gDepth, 0));
    vec4 world = pc.inverseViewProjection * vec4(uv * 2.0 - 1.0, depth, 1.0);
    v2fPos = world.xyz / world.w;
#ifdef PBR_LOCAL_VISIBILITY
    prepareLocalReceiver(normal.xyz);
#endif
    if (material.r < 0.0) {
        vec3 diffuse = material.gba;
        vec3 radiance = emission.rgb;
#ifdef PBR_LOCAL_VISIBILITY
        radiance += resolveLayerGloss(pixel);
#endif
        if (material.r > -1.0) {
            diffuse = diffuseProfile(pixel, normalize(normal.xyz), material, emission.a);
            radiance += diffuse - material.gba;
        }
        oColor = vec4(clamp(radiance, 0.0, 65504.0) * albedo.a, albedo.a);
        oSceneMask = vec4(1.0,0.0,0.0,1.0);
#ifdef PBR_LOCAL_VISIBILITY
        oSceneMask.gb = localMaskOutput();
#endif
#ifdef PBR_GI_SOURCE
        // Layered surfaces already omitted front-side ambient in the G-buffer.
        // Include its legacy share in the bounce source just like ordinary PBR.
        if (uScene.deferredSky > 0.0 && uScene.deferredSky < 1.0 && uScene.iblEnabled == 1u) {
            vec3 dir = environmentDirection(normalize(normal.xyz), uScene.iblParams.w);
            vec3 env = environmentColor(textureLod(uDiffuseEnvironment, dir, 0.0).rgb, uScene.environmentTint);
            diffuse += env * albedo.rgb * (normal.a * uScene.iblParams.x * uScene.iblParams.y *
                (1.0 - uScene.deferredSky));
        }
        oGiSource = vec4(clamp(diffuse * albedo.a, 0.0, 65504.0), 1.0);
#endif
        return;
    }
#ifdef PBR_CONTACT_SHADOWS
    float contact = contactOcclusion(pixel, normalize(normal.xyz), depth);
    contactVisibility = 1.0 - contact * uScene.directionalShadowSampling.w;
#endif
    // Indexed sources use negative RGB in the G-buffer. The camera sees
    // the actual glow, while only ordinary emitters enter the bounce source.
    vec3 color = evaluatePbr(albedo.rgb, emission.a, normal.a, material.r, abs(emission.rgb),
        normalize(normal.xyz), pbrUnpackDielectric(material.gba));
    oColor = vec4(color * albedo.a, albedo.a);
    oSceneMask = vec4(1.0, 0.0, 0.0, 1.0);
#ifdef PBR_LOCAL_VISIBILITY
    // R is bloom coverage, A is portal classification. G and B carry exact
    // hard masks or packed disk coverage for the main-view DI pass.
    oSceneMask.gb = localMaskOutput();
#endif
#ifdef PBR_GI_SOURCE
    // Match visible cutout coverage at the emitter as well as the receiver.
    oGiSource = vec4(clamp((giSource + max(emission.rgb, vec3(0.0))) * albedo.a, 0.0, 65504.0), 1.0);
#endif
}
