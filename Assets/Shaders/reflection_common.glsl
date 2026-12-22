#include "pbr_common.glsl"
#include "environment.glsl"
#include "pbr_scene.glsl"
#include "pbr_specular_ibl.glsl"

layout(set=1,binding=2) uniform sampler2D depthMap;
layout(set=1,binding=3) uniform sampler2D normals;
layout(set=1,binding=8) uniform sampler2D materialMap;
layout(set=1,binding=9) uniform sampler2D screenHits;
layout(push_constant) uniform Reflection {
    mat4 inverseVP;
    vec4 trace; // maximum roughness, ray length, strength, pixel step
    uvec4 mode; // hybrid, debug
} pc;

struct Receiver {
    vec3 normal;
    float roughness;
    float depth;
    vec4 material;
};

bool readReceiver(ivec2 pixel, out Receiver r) {
    r.depth = texelFetch(depthMap, pixel, 0).r;
    if (r.depth >= 1.0) return false;
    vec4 data = texelFetch(normals, pixel, 0);
    if (dot(data.xyz, data.xyz) < 0.25) return false;
    r.material = texelFetch(materialMap, pixel, 0);
    // Match deferred SSR on layered receivers and leave scattering profiles alone.
    if (r.material.r < 0.0 && r.material.r > -1.0) return false;
    r.roughness = r.material.r <= -1.0 ? -r.material.r - 1.0 : data.a;
    if (r.roughness > pc.trace.x) return false;
    r.normal = normalize(data.xyz);
    return true;
}

vec3 receiverPoint(ivec2 pixel, float z) {
    vec2 uv = (vec2(pixel) + 0.5) / vec2(textureSize(depthMap, 0));
    vec4 p = pc.inverseVP * vec4(uv * 2.0 - 1.0, z, 1.0);
    return p.xyz / p.w;
}

ivec2 receiverPixel(ivec2 cell, int corner) {
    return cell * int(pc.trace.w) + ivec2(corner & 1, corner >> 1);
}

vec4 screenHit(ivec2 pixel) {
    return pc.mode.x == 1u ? texelFetch(screenHits, pixel, 0) : vec4(0);
}

