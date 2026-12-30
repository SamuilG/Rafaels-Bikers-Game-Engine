// At most two local visibility segments per diffuse hit. Keep the strongest
// contribution exact and draw one sample from the rest. Demote the current
// maximum into the tail whenever a stronger light arrives.
uint hashPixel(uint seed);
struct LocalBounce {
    vec3 value;
    uint slot;
    float weight;
};

void offerLocal(inout LocalBounce best, inout LocalBounce tail, inout float total,
                vec3 value, uint slot, uint index) {
    float weight = rtgiLuma(value);
    if (weight <= 0.0) return;
    LocalBounce candidate = LocalBounce(value, slot, weight);
    if (weight > best.weight) {
        candidate = best;
        best = LocalBounce(value, slot, weight);
    }
    if (candidate.weight <= 0.0) return;
    total += candidate.weight;
    uint pixel = uint(gl_FragCoord.x) + (uint(gl_FragCoord.y) << 16u);
    // Use the arrival slot, including when the candidate is a demoted
    // maximum. The sample index advances even on the adaptive schedule.
    uint seed = pixel ^ (index * 0xb5297a4du) ^ (slot * 0x68e31da4u);
    float u = float(hashPixel(seed) >> 8u) * (1.0 / 16777216.0);
    if (u * total < candidate.weight) tail = candidate;
}

// The two linked-caster bits merge rigid and skinned objects. Only for a
// linked lamp with skins disabled must traversal reject the skinned suffix.
// All other rays can let Vulkan commit ordinary opaque triangles directly.
bool rigidLinkedBlocked(vec3 origin, vec3 dir, float end, uint mask) {
    rayQueryEXT ray;
    rayQueryInitializeEXT(ray, world, gl_RayFlagsNoOpaqueEXT | gl_RayFlagsTerminateOnFirstHitEXT,
                          mask, origin, 0.001, dir, end);
    while (rayQueryProceedEXT(ray)) {
        if (rayQueryGetIntersectionTypeEXT(ray, false) != gl_RayQueryCandidateIntersectionTriangleEXT) continue;
        uint id = rayQueryGetIntersectionInstanceCustomIndexEXT(ray, false);
        if (id >= uint(ssgi.viewAxes[0].z)) continue;
        if (!hasCutouts(cutouts()) || covered(cutouts(), id, rayQueryGetIntersectionPrimitiveIndexEXT(ray, false),
                                             rayQueryGetIntersectionBarycentricsEXT(ray, false)))
            rayQueryConfirmIntersectionEXT(ray);
    }
    return rayQueryGetIntersectionTypeEXT(ray, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

vec3 visibleLocal(LocalBounce light, vec3 origin) {
    if (light.weight <= 0.0) return vec3(0);
    GpuLight lamp = uScene.lights[light.slot];
    vec3 segment = lamp.position.xyz - origin;
    float d = length(segment);
    if (d <= 0.003) return light.value;
    vec3 dir = segment / d;
    float end = d - 0.002;
    uint mask = localCasterMask(lamp.params.w, cutouts(), rtgiCasterMask());
    bool blocked;
    if (lamp.params.w == 3.0 && surfaceMask() == 1u)
        blocked = rigidLinkedBlocked(origin, dir, end, mask);
    else
        blocked = rtgiBlocked(origin, dir, end, mask);
    return blocked ? vec3(0) : light.value;
}
