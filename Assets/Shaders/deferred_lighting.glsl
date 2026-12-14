#include "pbr_common.glsl"
#include "environment.glsl"
#include "pbr_scene.glsl"
const float PI = 3.14159265359;
vec3 v2fPos;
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
layout(set = 1, binding = 4) uniform sampler2D gDepth;
layout(push_constant) uniform DeferredParameters {
    mat4 inverseViewProjection;
    vec4 clearColor;
} pc;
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
    vec3 color = evaluatePbr(albedo.rgb, emission.a, normal.a, material.r, emission.rgb,
        normalize(normal.xyz), pbrUnpackDielectric(material.gba));
    oColor = vec4(color * albedo.a, albedo.a);
    oSceneMask = vec4(1.0, 0.0, 0.0, 1.0);
#ifdef PBR_GI_SOURCE
    oGiSource = vec4(clamp(giSource + emission.rgb, vec3(0.0), vec3(65504.0)), 1.0);
#endif
}
