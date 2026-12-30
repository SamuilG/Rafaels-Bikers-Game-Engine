// The main Deferred pass owns the exact GGX response. Test each selected
// light at most once and export its visibility to both ReSTIR stages.
#include "ray_cutout.glsl"
#include "packed_radiance.glsl"
#include "local_shadow_common.glsl"
layout(set=2, binding=0) uniform accelerationStructureEXT localWorld;
uint localTests = 0u, localBlocked = 0u;
float localFade;
vec3 localOrigin;
vec3 localNormal;
float localFootprint;
uvec2 localCoverage = uvec2(0);

vec2 localMaskOutput() {
    return any(notEqual(localCoverage, uvec2(0))) ? -vec2(localCoverage) : vec2(localTests,localBlocked);
}

void prepareLocalReceiver(vec3 normal) {
    float range = uintBitsToFloat(pc.local.y);
    vec3 view = uScene.cameraPos.xyz - v2fPos;
    float distanceToEye = length(view);
    localFade = 1.0 - smoothstep(0.85*range,range,distanceToEye);
    // Offset along the geometric plane rather than a perturbed wet-road
    // normal. Reject derivatives across silhouettes and degenerate quads.
    vec3 dx = dFdx(v2fPos), dy = dFdy(v2fPos);
    vec3 g = cross(dx,dy);
    float footprint = max(0.001,distanceToEye / (abs(uScene.projection[1][1])*float(textureSize(gDepth,0).y)));
    vec3 n = normalize(normal);
    if (dot(g,g) > 1e-22 && max(dot(dx,dx),dot(dy,dy)) < 1024.0*footprint*footprint) {
        g = normalize(g);
        if (abs(dot(g,n)) > 0.5) n = dot(g,view) >= 0.0 ? g : -g;
    }
    localNormal = normalize(normal);
    localFootprint = footprint;
    float ulp = max(max(abs(v2fPos.x),abs(v2fPos.y)),abs(v2fPos.z)) * 1.1920929e-7;
    localOrigin = v2fPos + n * max(4.0*ulp,clamp(0.12*footprint,0.002,0.025));
}

float localSegment(uint slot, vec3 delta) {
    float d = length(delta);
    if (d <= 0.004) return 1.0;
    rayQueryEXT ray;
    uint mask = localCasterMask(uScene.lights[slot].params.w, pc.local.zw,
        0x0cu | (hasCutouts(pc.local.zw) ? 0x30u : 0u));
    rayQueryInitializeEXT(ray,localWorld,cutoutFlags(pc.local.zw) | gl_RayFlagsTerminateOnFirstHitEXT,
                          mask,localOrigin,0.001,delta/d,d-0.002);
    traverseMasked(ray,pc.local.zw);
    return rayQueryGetIntersectionTypeEXT(ray,true) == gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : 0.0;
}

#ifdef PBR_LOCAL_QUADS
// Only active invocations at this call site may donate a result. A subgroup
// may span multiple quads and a partially covered quad can have helper lanes.
uint localVotes(bool value) {
    uvec4 votes = subgroupBallot(value && !gl_HelperInvocation);
    uint lane = gl_SubgroupInvocationID;
    return (votes[lane >> 5u] >> (lane & 28u)) & 15u;
}
bool sameReceiver(uint slot, uint donor, float reuse) {
    vec3 diff = localOrigin - subgroupShuffle(localOrigin, donor);
    vec3 n = subgroupShuffle(localNormal, donor);
    float radius = min(.12,localFootprint * 6.0) * reuse;
    vec2 pixelDelta = abs(gl_FragCoord.xy - subgroupShuffle(gl_FragCoord.xy, donor));
    return slot == subgroupShuffle(slot, donor) && max(pixelDelta.x,pixelDelta.y) <= 1.0 &&
        dot(localNormal,n) >= 1.0-.14*reuse && dot(diff,diff) <= radius*radius &&
        abs(dot(n,diff)) <= .0005 + .14*radius;
}
#endif

float hardLocalVisibility(uint slot, vec3 delta, float reuse) {
#ifdef PBR_LOCAL_QUADS
    uint live = localVotes(true);
    uint lane = gl_SubgroupInvocationID & 3u;
    uint donor = live != 0u ? uint(findLSB(live)) : lane;
    uint source = (gl_SubgroupInvocationID & ~3u) | donor;
    bool borrow = sameReceiver(slot,source,reuse) && lane != donor && reuse > 0.0;
    float result = 0.0;
    if (!borrow) result = localSegment(slot, delta);
    // A divergent traversal may reconverge later than the source-level if.
    // In that case trace locally, never shuffle from an inactive invocation.
    bool available = (localVotes(!borrow) & (1u << donor)) != 0u;
    float sharedResult = subgroupShuffle(result,available ? source : gl_SubgroupInvocationID);
    if (borrow) return available ? sharedResult : localSegment(slot, delta);
    return result;
#else
    return localSegment(slot, delta);
#endif
}

float diskVisibility(uint slot, vec3 delta, vec2 quality) {
    float distanceToLight = length(delta);
    if (distanceToLight <= .004) return 1.0;
    float radius = min(quality.y * localFade, .45*distanceToLight);
    uint policy = uScene.localVisibilityMask >> 16u;
    bool pair = localDiskPair(policy,radius,distanceToLight);
    GpuLight light = uScene.lights[slot];
    vec3 axis = light.position.w == 2.0 ? -normalize(light.direction.xyz) : delta / distanceToLight;
    float sum = 0.0;
    bool pooled = false;
#ifdef PBR_LOCAL_QUADS
    uint live = localVotes(true);
    uint leader = live == 15u ? gl_SubgroupInvocationID & ~3u : gl_SubgroupInvocationID;
    bool similar = sameReceiver(slot,leader,quality.x);
    bool together = localVotes(similar && live == 15u && quality.x > 0.0) == 15u;
    // A clear pair alone can miss a thin penumbra running parallel to it.
    // Keep the original four lane/tap assignments at shadow edges. Only
    // skip the second pair if every voting neighbour also sees clear light.
    bool pairQuad = localVotes(pair) == 15u;
    if (together) {
        uint lane = gl_SubgroupInvocationID & 3u;
        bool pilot = !pairQuad || lane < 2u;
        float sampleValue = 1.0;
        vec3 target = delta + localDiskOffset(axis,radius,lane);
        if (pilot) sampleValue = localSegment(slot, target);
        uvec4 blockers = subgroupBallot(sampleValue < .5 && !gl_HelperInvocation);
        bool complete = localVotes(true) == 15u;
        if (pairQuad && complete && all(equal(blockers,uvec4(0)))) return 1.0;
        if (!pilot) sampleValue = localSegment(slot, target);
        uint votes = localVotes(sampleValue > .5);
        uint blocked = localVotes(sampleValue <= .5);
        pooled = (votes | blocked) == 15u && (votes & blocked) == 0u;
        sum = pooled ? float(bitCount(votes)) : 0.0;
    }
#endif
    if (!pooled) {
        // Silhouettes, incompatible normals and devices without subgroup
        // support use a local pair and never borrow an inactive lane.
        uint taps = pair ? 2u : 4u;
        for (uint i=0u; i<taps; ++i) {
            sum += localSegment(slot, delta + localDiskOffset(axis,radius,i));
            if (i == 1u && sum < 2.0) taps = 4u;
        }
        if (taps == 2u) return sum*.5;
    }
    if (sum == 0.0 || sum == 4.0 || !localDiskRefine(policy)) return sum*.25;
    // Only a penumbra pays for refinement. Take these rays at this receiver,
    // even for shared quads, to preserve motion and contact detail.
    for (uint i=4u; i<8u; ++i) sum += localSegment(slot, delta + localDiskOffset(axis,radius,i));
    return sum*.125;
}

float traceLocalLight(uint slot, vec3 lamp) {
    vec3 delta = lamp - localOrigin;
    uint index = uint(bitCount(pc.local.x & ((1u << slot)-1u)));
    vec2 quality = unpackUnorm2x16(uScene.localVisibilityQuality);
    if (quality.y > 0.0) {
        float value = diskVisibility(slot,delta,quality);
        uint code = 1u + uint(round(16.0*value));
        localCoverage[index >> 1u] |= code << (5u * (index & 1u));
        return value;
    }
    float value = hardLocalVisibility(slot,delta,quality.x);
    localTests |= 1u << index;
    if (value == 0.0) localBlocked |= 1u << index;
    return value;
}

// Materials with independent coat normals or tangent-space lobes are shaded
// in the G-buffer. Do not reconstruct an approximate second GGX lobe here.
layout(set=2, binding=2) uniform usampler2D localLayerGloss;
vec3 resolveLayerGloss(ivec2 pixel) {
    uvec4 terms = texelFetch(localLayerGloss,pixel,0);
    vec3 sum = vec3(0.0);
    uint lights = pc.local.x;
    for (int lane = 0; lights != 0u && lane < 4; ++lane) {
        uint id = uint(findLSB(lights));
        uint v = terms[lane];
        if (v != 0u) sum += unpackSignal(v) * traceLocalLight(id,uScene.lights[id].position.xyz);
        lights &= lights - 1u;
    }
    return sum;
}
