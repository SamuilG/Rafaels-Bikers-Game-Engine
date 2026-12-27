#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_buffer_reference_uvec2 : require
#include "ray_cutout.glsl"
#include "pbr_scene.glsl"
#include "reflection_view.glsl"

layout(set=1, binding=1) uniform sampler2D normals;
layout(set=1, binding=3) uniform sampler2D material;
layout(set=1, binding=4) uniform sampler2D depths;
layout(set=2, binding=0) uniform accelerationStructureEXT world;
layout(push_constant) uniform Contact {
    vec4 limits; // ray length, fade end, normal bias, strength
    uvec4 trace; // pixel step, instance mask, shared cutout table address
} pc;
layout(location=0) out float occlusion;

vec3 viewPosition(ivec2 pixel, ivec2 size) {
    return reflectionViewPosition((vec2(pixel) + 0.5) / vec2(size), texelFetch(depths,pixel,0).r);
}

// Use geometry rather than a tangent-space normal for the offset. At a depth
// break, take the finite difference from the side nearer the center plane.
vec3 tangent(ivec2 pixel, ivec2 stepDir, ivec2 size, vec3 center) {
    vec3 a = center - viewPosition(max(pixel - stepDir, ivec2(0)), size);
    vec3 b = viewPosition(min(pixel + stepDir, size - 1), size) - center;
    if (dot(a,a) == 0.0) return b;
    if (dot(b,b) == 0.0) return a;
    return abs(a.z) < abs(b.z) ? a : b;
}

void main() {
    occlusion = 0.0;
    ivec2 size = textureSize(depths,0);
    int stepSize = int(pc.trace.x);
    ivec2 pixel = min(ivec2(gl_FragCoord.xy) * stepSize + (stepSize - 1), size - 1);
    float depth = texelFetch(depths,pixel,0).r;
    if (depth >= 1.0) return;
    vec3 v = reflectionViewPosition((vec2(pixel) + 0.5) / vec2(size), depth);
    float distanceToEye = length(v);
    if (distanceToEye >= pc.limits.y) return;
    vec3 N = texelFetch(normals,pixel,0).xyz;
    vec3 L = uScene.lights[0].position.xyz;
    // Negative material codes store already lit layered surfaces.
    if (dot(N,N) < 0.25 || dot(N,L) <= 0.0 || texelFetch(material,pixel,0).r < 0.0) return;

    mat3 toWorld = transpose(mat3(uScene.camera));
    vec3 dx = tangent(pixel, ivec2(1,0), size, v);
    vec3 dy = tangent(pixel, ivec2(0,1), size, v);
    vec3 geometric = cross(dx,dy);
    float footprint = 2.0 * abs(v.z) / (float(size.y) * abs(uScene.projection[1][1]));
    if (dot(geometric,geometric) > 1e-22 && max(abs(dx.z),abs(dy.z)) < 16.0 * footprint) {
        if (dot(geometric,v) > 0.0) geometric = -geometric;
        N = toWorld * normalize(geometric);
    } else {
        N = normalize(N);
    }
    float cosine = dot(N,L);
    if (cosine <= 0.0) return;
    vec3 point = uScene.cameraPos.xyz + toWorld * v;
    float ulp = max(max(abs(point.x),abs(point.y)),abs(point.z)) * 1.1920929e-7;
    float bias = max(pc.limits.z, max(4.0 * ulp, 0.06 * footprint));
    float tMin = max(0.0001, 0.25 * bias);
    if (tMin >= pc.limits.x) return;
    // Nearest blocker keeps the length fade independent of traversal order.
    rayQueryEXT ray;
    rayQueryInitializeEXT(ray, world, cutoutFlags(pc.trace.zw), pc.trace.y,
        point + N * bias, tMin, L, pc.limits.x);
    traverseMasked(ray, pc.trace.zw);
    if (rayQueryGetIntersectionTypeEXT(ray,true) == gl_RayQueryCommittedIntersectionNoneEXT) return;
    float t = rayQueryGetIntersectionTEXT(ray,true);
    float range = 1.0 - smoothstep(0.75 * pc.limits.y, pc.limits.y, distanceToEye);
    float nearHit = 1.0 - smoothstep(0.6 * pc.limits.x, pc.limits.x, t);
    occlusion = pc.limits.w * range * nearHit * smoothstep(0.0, 0.06, cosine);
}
