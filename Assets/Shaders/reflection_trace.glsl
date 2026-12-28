#define REFLECTION_TRACE
#include "reflection_common.glsl"
layout(set=1,binding=0) uniform accelerationStructureEXT world;
#include "reflection_hit.glsl"

layout(location=0) out vec4 hit;
#ifdef REFLECTION_QUALITY
#include "reflection_sample.glsl"
#include "reflection_ggx.glsl"
layout(location=1) out uvec2 sampleInfo;
#endif

// Half precision represents every integer through 2048. Use the low two
// bits for the chosen receiver in a 2x2 cell. A range code of zero is a miss.
float hitCode(int corner, float distanceToHit) {
    float code = 0.0;
    if (distanceToHit > 0.0)
        code = 1.0 + round(510.0 * log2(1.0 + distanceToHit) / log2(1.0 + pc.trace.y));
    return code * 4.0 + float(corner);
}

void main() {
    // A negative code means that all receivers were skipped.
#ifdef REFLECTION_QUALITY
    hit = vec4(0);
    sampleInfo = uvec2(0);
#else
    hit = vec4(0,0,0,-1);
#endif
    if (pc.trace.z <= 0.0 && pc.mode.y == 0u) return;
    ivec2 cell = ivec2(gl_FragCoord.xy);
    ivec2 pixel;
    Receiver r;
    // A screen hit or rough surface at the usual sample must not hide a
    // thin reflector on another pixel of this cell. Still trace at most once.
    int chosen = -1;
    for (int i = pc.trace.w == 1.0 ? 0 : 3; i >= 0; --i) {
        pixel = receiverPixel(cell, i);
        if (any(greaterThanEqual(pixel, textureSize(depthMap, 0)))) continue;
        if (readReceiver(pixel, r) && screenHit(pixel).a < 0.999) {
            chosen = i;
            break;
        }
    }
    if (chosen < 0) return;
    vec3 offset = receiverOffset(pixel, r.depth);
    vec3 dir = reflect(normalize(offset), r.normal);
#ifdef REFLECTION_QUALITY
    float gloss = glossyAmount(r.roughness);
    float weight = 1.0;
    if (gloss > 0.0) {
        if (dot(dir, r.normal) <= 0.0) return;
        dir = glossyRay(normalize(-offset), r.normal, max(0.001, gloss * pbrAlpha(r.roughness)),
            reflectionSample(cell), weight);
    }
    sampleInfo = packGeometry(r, chosen, 0.0, 0u);
    hit.a = weight;
#endif
    if (dot(dir, r.normal) <= 0.0) return;
    // Scale the offset with the reconstruction error at grazing angles and
    // large world coordinates. Keep thin geometry visible at short range.
    vec3 point = uScene.cameraPos.xyz + offset;
    vec3 magnitude = abs(point);
    float ulp = max(magnitude.x, max(magnitude.y, magnitude.z)) * 1.1920929e-7;
    float bias = clamp(ulp * abs(pc.transform[2].w) * dot(-offset, r.normal), 0.004, 0.06);
    vec3 origin = point + r.normal * bias;
    rayQueryEXT ray;
    uint flags = cutoutFlags(pc.cutouts);
#ifdef REFLECTION_TEXTURES
    if ((pc.mode.z & 8u) != 0u) flags = gl_RayFlagsNoOpaqueEXT;
#endif
    rayQueryInitializeEXT(ray, world, flags, reflectionMask(), origin, 0.002, dir, pc.trace.y);
#ifdef REFLECTION_TEXTURES
    if ((pc.mode.z & 8u) != 0u) {
        // Original reflection-only path, retaining its quality-dependent mip.
        while (rayQueryProceedEXT(ray)) {
            if (rayQueryGetIntersectionTypeEXT(ray, false) == gl_RayQueryCandidateIntersectionTriangleEXT &&
                acceptsCutout(rayQueryGetIntersectionInstanceCustomIndexEXT(ray, false),
                    rayQueryGetIntersectionPrimitiveIndexEXT(ray, false), rayQueryGetIntersectionBarycentricsEXT(ray, false)))
                rayQueryConfirmIntersectionEXT(ray);
        }
    } else
#endif
        traverseMasked(ray, pc.cutouts);
#ifndef REFLECTION_QUALITY
    hit = vec4(0,0,0,hitCode(chosen, 0.0));
#endif
    if (rayQueryGetIntersectionTypeEXT(ray, true) != gl_RayQueryCommittedIntersectionTriangleEXT) return;
    float t = rayQueryGetIntersectionTEXT(ray, true);
    uint id = rayQueryGetIntersectionInstanceCustomIndexEXT(ray, true);
    uint prim = rayQueryGetIntersectionPrimitiveIndexEXT(ray, true);
    vec2 bary = rayQueryGetIntersectionBarycentricsEXT(ray, true);
    mat4x3 object = rayQueryGetIntersectionObjectToWorldEXT(ray, true);
#ifdef REFLECTION_QUALITY
    float pixelCone = (2.0 * pc.trace.w) /
        max(1.0, abs(uScene.projection[1][1]) * float(textureSize(depthMap, 0).y));
    float footprint = (length(offset) + t) * pixelCone + t * gloss * r.roughness * r.roughness * 0.03;
    mat3 normalMatrix = transpose(mat3(rayQueryGetIntersectionWorldToObjectEXT(ray, true)));
    float skinMotion;
    hit.rgb = reflectionHit(id, prim, bary, object, origin + dir * t, -dir, normalMatrix, footprint, skinMotion);
    // A moving reflected object can cross a stationary mirror. Include its
    // rigid pose in the compact key so that a mirror cannot keep its old image.
    uint pose = floatBitsToUint(dot(object[3], vec3(1,3,7)) + dot(object[0], vec3(11,5,3)));
    uint key = reflectionHash(id ^ pose);
    // Even a narrow GGX lobe may hit a different object on the next
    // frame. Use the rigid motion key for all stochastic rays.
    if (stabilizedGgx() && gloss > 0.0)
        key = 1u + (id & 127u);
    if (hasSkins()) {
        key &= 255u;
        if (skinMotion >= 0.0) {
            float pixels = skinMotion / max(1e-6, (length(offset) + t) * pixelCone);
            uint speed = pixels < 0.15 ? 0u : pixels < 0.6 ? 1u : pixels < 1.5 ? 2u : 3u;
            // The animated suffix has at most 64 consecutive indices. Its low
            // six bits are unique even when the suffix straddles a multiple of 64.
            key = 256u | (speed << 6u) | (id & 63u);
        }
    }
    sampleInfo = packGeometry(r, chosen, t, key);
#else
    vec3 radiance = reflectionHit(id, prim, bary, object, origin + dir * t, -dir);
    hit = vec4(radiance, hitCode(chosen, t));
#endif
}

