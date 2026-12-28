#include "pbr_common.glsl"
#include "environment.glsl"
#include "pbr_scene.glsl"
#include "pbr_specular_ibl.glsl"
#include "reflection_view.glsl"

layout(set=1,binding=2) uniform sampler2D depthMap;
layout(set=1,binding=3) uniform sampler2D normals;
layout(set=1,binding=8) uniform sampler2D materialMap;
layout(set=1,binding=9) uniform sampler2D screenHits;
layout(push_constant) uniform Reflection {
#ifdef STABILIZED_FILTER
    mat3x4 previousBasis;
    uvec4 movedRigidHits;
#else
    mat4 transform; // inverse VP for trace, previous jittered VP for filter
#endif
    vec4 trace; // maximum roughness, ray length, strength, pixel step
    // Flags: 1 GGX, 2 history, 4 stabilized, 8 cutouts, 16 refine, 32 motion,
    // 64 skins, bits 8..15 SSR mix.
    uvec4 mode; // hybrid, debug, flags, sequence
    vec4 filterParams; // mirror threshold, spatial strength, history cap, texture cap (clip sigma after trace)
#ifdef REFLECTION_TRACE
    uvec2 cutouts;
#else
    vec4 eyeDelta;
#endif
} pc;

bool stabilizedGgx() { return (pc.mode.z & 4u) != 0u; }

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

// At depth near one, directly applying inverse VP cancels two large
// translations and can put the ray behind its own wall. Stay relative
// to the eye until the trace needs a world-space origin.
vec3 receiverOffset(ivec2 pixel, float z) {
    vec2 uv = (vec2(pixel) + 0.5) / vec2(textureSize(depthMap, 0));
    return transpose(mat3(uScene.camera)) * reflectionViewPosition(uv, z);
}

ivec2 receiverPixel(ivec2 cell, int corner) {
    return cell * int(pc.trace.w) + ivec2(corner & 1, corner >> 1);
}

vec4 screenHit(ivec2 pixel) {
    return pc.mode.x == 1u ? texelFetch(screenHits, pixel, 0) : vec4(0);
}

