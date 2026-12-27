#include "reflection_common.glsl"
layout(set=1,binding=0) uniform accelerationStructureEXT world;
#include "reflection_hit.glsl"

layout(location=0) out vec4 hit;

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
    hit = vec4(0,0,0,-1);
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
    if (dot(dir, r.normal) <= 0.0) return;
    // Scale the offset with the reconstruction error at grazing angles and
    // large world coordinates. Keep thin geometry visible at short range.
    vec3 point = uScene.cameraPos.xyz + offset;
    vec3 magnitude = abs(point);
    float ulp = max(magnitude.x, max(magnitude.y, magnitude.z)) * 1.1920929e-7;
    float bias = clamp(ulp * abs(pc.inverseVP[2].w) * dot(-offset, r.normal), 0.004, 0.06);
    vec3 origin = point + r.normal * bias;
    rayQueryEXT ray;
    rayQueryInitializeEXT(ray, world, gl_RayFlagsOpaqueEXT, 0xff, origin, 0.002, dir, pc.trace.y);
    while (rayQueryProceedEXT(ray)) {}
    hit = vec4(0,0,0,hitCode(chosen, 0.0));
    if (rayQueryGetIntersectionTypeEXT(ray, true) != gl_RayQueryCommittedIntersectionTriangleEXT) return;
    float t = rayQueryGetIntersectionTEXT(ray, true);
    vec3 radiance = reflectionHit(rayQueryGetIntersectionInstanceCustomIndexEXT(ray, true),
        rayQueryGetIntersectionPrimitiveIndexEXT(ray, true), rayQueryGetIntersectionBarycentricsEXT(ray, true),
        rayQueryGetIntersectionObjectToWorldEXT(ray, true), origin + dir * t, -dir);
    hit = vec4(radiance, hitCode(chosen, t));
}

