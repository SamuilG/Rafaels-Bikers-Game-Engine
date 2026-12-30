// When explicit sampling is enabled, the visible receiver and a probe ray's
// secondary hit use the same estimator for compact emissive meshes.
#include "ray_cutout.glsl"
layout(set = 0, binding = 0) uniform accelerationStructureEXT ddgiWorld;
layout(std430, set = 0, binding = 5) readonly buffer DdgiTexels { uvec2 ddgiTexels[]; };

// Keep standalone DDGI's rigid range. The cache follows RTGI's caster
// bits so non-casters and blended surfaces cannot shadow a second bounce.
uint ddgiCasterMask() {
    uint rigid = rtgiCache() ? (4u | (hasCutouts(grid.cutouts) ? 16u : 0u)) : 1u;
    return rigid | (grid.skinMask & 0x28u);
}

// Private to the current ray. The screen-space emitter pass never reads
// this signal. The compiler can drop the custom-index query there.
bool animatedHit = false;
void noteCaster(rayQueryEXT shadow) {
    if (grid.skinMask != 0u && rayQueryGetIntersectionInstanceCustomIndexEXT(shadow, true) >= (grid.skinMask >> 8u))
        animatedHit = true;
}

bool ddgiOccluded(vec3 point, vec3 toLight, float distance, float shadowMode) {
    rayQueryEXT shadow;
    rayQueryInitializeEXT(shadow, ddgiWorld, cutoutFlags(grid.cutouts) | gl_RayFlagsTerminateOnFirstHitEXT,
        localCasterMask(shadowMode, grid.cutouts, ddgiCasterMask()), point, 0.001, toLight, distance);
    traverseMasked(shadow, grid.cutouts);
    if (rayQueryGetIntersectionTypeEXT(shadow, true) == gl_RayQueryCommittedIntersectionNoneEXT) return false;
    noteCaster(shadow);
    return true;
}

float emitterVisibility(vec3 origin, vec3 dir, float distance, float radius) {
    float inner = clamp(radius * 0.5, 0.03, 0.2);
    if (distance <= inner + 0.002) return 1.0;
    // A housing crossing the extent of the source only obscures part of
    // the light. Use the closest blocker so a nearby wall still wins.
    rayQueryEXT shadow;
    rayQueryInitializeEXT(shadow, ddgiWorld, cutoutFlags(grid.cutouts),
        ddgiCasterMask(), origin, 0.001, dir, distance - inner);
    traverseMasked(shadow, grid.cutouts);
    if (rayQueryGetIntersectionTypeEXT(shadow, true) == gl_RayQueryCommittedIntersectionNoneEXT) return 1.0;
    noteCaster(shadow);
    float remaining = distance - rayQueryGetIntersectionTEXT(shadow, true);
    return 1.0 - smoothstep(inner, min(0.48, 3.5 * inner), remaining);
}

const float kEmitterBias = 0.012;

uvec2 emitterBucket(vec3 point) {
    uvec2 table = ddgiTexels[0];
    if (table.x == 0u) return uvec2(0);
    // EmitterGrid inserts a reference in every overlapping 8 m cell.
    // Bucket ranges are in 32-bit words, light addresses in uvec2 units.
    uvec3 cell = uvec3(ivec3(floor(point * 0.125)));
    uint hash = (cell.x * 73856093u) ^ (cell.y * 19349663u) ^ (cell.z * 83492791u);
    return ddgiTexels[table.x + (hash & table.y)];
}

vec3 emitterContribution(uint a, vec3 origin, vec3 n, out vec3 direction,
                         out float distanceToLamp, out float radius) {
    vec4 lamp = uintBitsToFloat(uvec4(ddgiTexels[a], ddgiTexels[a + 1u]));
    vec3 delta = lamp.xyz - origin;
    float d2 = dot(delta, delta);
    float facing = dot(n, delta);
    bool enhanced = (grid.revision.y & 1024u) != 0u;
    bool direct = (grid.revision.y & 256u) != 0u;
    vec4 model = direct ? grid.basis : grid.diRows;
    float range2 = enhanced ? lamp.w * model.x : lamp.w;
    if (d2 >= range2 || facing <= 0.0 || d2 < 1e-6) return vec3(0);
    vec4 flux = uintBitsToFloat(uvec4(ddgiTexels[a + 2u], ddgiTexels[a + 3u]));
    float invD = inversesqrt(d2);
    direction = delta * invD;
    distanceToLamp = d2 * invD;
    if (enhanced) {
        // The integral of max(0,cos(theta)) over the sphere is pi, so
        // 4*cos+ has the same mean power as the old isotropic profile.
        // Closed or two-sided clusters retain isotropic support.
        vec4 axis = unpackSnorm4x8(ddgiTexels[a+4u].x);
        float weight = model.y * smoothstep(.2,.95,axis.w);
        float lobe = 4.0 * clamp(dot(axis.xyz,-direction),0.0,1.0);
        flux *= model.z; // Calibrate flux and projected area together.
        flux.rgb *= mix(1.0,lobe,weight);
        if (!direct) flux.rgb *= model.w;
    }
    radius = sqrt(flux.w);
    // flux.rgb = radiance * disk radius squared. Use its projected
    // solid angle, with a smooth tail beyond half the influence range.
    float fade = 1.0 - smoothstep(0.25, 1.0, d2 / range2);
    vec3 light = flux.rgb * (facing * invD * fade / (d2 + flux.w));
    if (max(light.r, max(light.g, light.b)) < 0.0001) return vec3(0);
    return light;
}

vec3 ddgiEmitters(vec3 point, vec3 n, float bias) {
    if ((grid.revision.y & 128u) == 0u) return vec3(0);
    uvec2 refs = emitterBucket(point);
    vec3 sum = vec3(0);
    vec3 origin = point + n * bias;
    for (uint i = refs.x; i < refs.y; ++i) {
        uint a = ddgiTexels[i >> 1u][i & 1u];
        vec3 dir;
        float d, radius;
        vec3 light = emitterContribution(a, origin, n, dir, d, radius);
        if (any(greaterThan(light, vec3(0)))) sum += light * emitterVisibility(origin, dir, d, radius);
    }
    float peak = max(sum.r, max(sum.g, sum.b));
    return sum * (grid.spacing.w / max(peak, grid.spacing.w));
}

vec3 ddgiEmitters(vec3 point, vec3 n) {
    return ddgiEmitters(point, n, kEmitterBias);
}
