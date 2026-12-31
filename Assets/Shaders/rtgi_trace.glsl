#define SSGI_SET 1
#include "ssgi_common.glsl"
#include "ray_cutout.glsl"
#include "pbr_scene.glsl"
#include "reflection_view.glsl"

layout(set = 1, binding = 6) uniform accelerationStructureEXT world;
struct Mesh { uvec2 positions, indices, entity; uint material, skinVertices; };
layout(std430, set = 1, binding = 3) readonly buffer MeshData { Mesh meshes[]; };
layout(std430, set = 1, binding = 5) readonly buffer DdgiTexels { uvec2 ddgiTexels[]; };
#define DDGI_MATERIAL_SET 1
#include "ddgi_material.glsl"
layout(location = 0) out vec4 indirect;

#ifdef RTGI_CACHE
// A read-only view of the atlas after this frame's DDGI integration.
// The history set remains at 2, even when Classic leaves that set unbound.
#define DDGI_PROBE_SET 3
#include "ddgi_common.glsl"
#include "ddgi_sampling.glsl"

bool cacheOnly() { return (ssgi.flags & (1u << 24u)) != 0u; }

vec3 cachedBounce(vec3 point, vec3 n, vec3 diffuse, out float trust) {
    // Give the distributed scheduler one full sweep, then fade in over
    // the next. Missing cells contribute zero, never unoccluded IBL.
    float progress = float(grid.work.z) + float(grid.work.x) / float(gridSize());
    trust = 0.0;
    float ramp = smoothstep(1.0, 2.0, progress);
    float gain = grid.settings.w * ramp;
    if (gain <= 0.0 || !any(greaterThan(diffuse, vec3(0)))) return vec3(0);
    vec4 sky;
    float coverage;
    vec3 light = gatherIrradiance(point, n, vec3(0), true, sky, coverage, trust);
    trust *= ramp;
    // Only a hit can reflect this sky lobe. A primary miss still goes
    // through RTGI visibility. Both probe lobes already include 1/pi.
    if (traceSky())
        light += sky.rgb * (coverage * grid.environment.x * grid.environment.y * grid.sky.y);
    return diffuse * gain * light;
}
#endif

layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer Positions { float v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer Indices { uint v[]; };

vec3 positionAt(Positions positions, uint vertex) {
    uint i = vertex * 3u;
    return vec3(positions.v[i], positions.v[i+1u], positions.v[i+2u]);
}

uvec2 cutouts() { return floatBitsToUint(ssgi.viewAxes[0].xy); }
#ifdef RTGI_GUIDED
#include "rtgi_sampling.glsl"
#else
// The classic pipeline only ever sees the rigid prefix.
uint surfaceMask() { return 1u; }
#endif

uint rtgiCasterMask() {
    // Only solid shadow casters and alpha-tested casters with a mask table.
    uint casters = 4u | (hasCutouts(cutouts()) ? 16u : 0u);
#ifdef RTGI_GUIDED
    if (surfaceMask() == 3u) casters |= 8u | (hasCutouts(cutouts()) ? 32u : 0u);
#endif
    return casters;
}

bool rtgiBlocked(vec3 origin, vec3 dir, float distanceToLight, uint casters) {
    rayQueryEXT shadow;
    rayQueryInitializeEXT(shadow, world, cutoutFlags(cutouts()) | gl_RayFlagsTerminateOnFirstHitEXT,
        casters, origin, 0.001, dir, distanceToLight);
    traverseMasked(shadow, cutouts());
    bool blocked = rayQueryGetIntersectionTypeEXT(shadow, true) != gl_RayQueryCommittedIntersectionNoneEXT;
#ifdef RTGI_GUIDED
    if (blocked) characterHit(rayQueryGetIntersectionInstanceCustomIndexEXT(shadow, true));
#endif
    return blocked;
}

#include "rtgi_local.glsl"
#ifdef RTGI_RESTIR
#include "rtgi_reservoir.glsl"
#endif

vec3 outgoing(vec3 point, vec3 n, vec3 diffuse, vec3 emission, uint index) {
    vec3 radiance = emission;
    if (!any(greaterThan(diffuse, vec3(0.0)))) return radiance;
#if defined(RTGI_CACHE) && !defined(RTGI_HYBRID)
    // Keep the direct sun, local lights and emission diagnostics isolated.
    float trust;
    if (rtgiDebug() == 0u || rtgiDebug() >= 4u)
        radiance += cachedBounce(point, n, diffuse, trust);
    if (cacheOnly()) return radiance;
#endif
    LocalBounce best = LocalBounce(vec3(0), 0u, 0.0);
    LocalBounce tail = best;
    float total = 0.0;
    uint shadowMask = uint(ssgi.projection[0].y);
    for (uint i = 0u; i < uScene.lightCount; ++i) {
        GpuLight light = uScene.lights[i];
        bool sun = light.position.w == 0.0;
#ifdef RTGI_GUIDED
        if ((rtgiDebug() == 1u && !sun) || (rtgiDebug() == 2u && sun)) continue;
#endif
        vec3 l = light.position.xyz - (sun ? vec3(0.0) : point);
        float d = length(l);
        if (d < 0.002 || (!sun && d >= light.direction.w)) continue;
        l /= d;
        float falloff = sun ? 1.0 : max(1.0 - d / light.direction.w, 0.0);
        float factor = dot(n, l) * falloff * falloff * light.color.w;
        if (factor <= 0.0) continue;
        if (light.position.w == 2.0) {
            float angle = dot(-l, normalize(light.direction.xyz));
            factor *= clamp((angle - light.params.y) / max(0.00001, light.params.x - light.params.y), 0.0, 1.0);
        }
        if (sun && i == 0u) {
            if ((ssgi.flags & 0x10000u) != 0u && rtgiBlocked(point + n * 0.002, l, 5000.0, rtgiCasterMask())) continue;
            factor *= cloudSunVisibility(uScene.atmosphere, point);
        }
        vec3 value = light.color.rgb * diffuse * (factor * 0.318309886);
        if (!sun && (shadowMask & (1u << i)) != 0u)
            offerLocal(best, tail, total, value, i, index);
        else
            radiance += value;
    }
    if (best.weight > 0.0) {
        float magnitude = max(abs(point.x), max(abs(point.y), abs(point.z)));
        vec3 origin = point + n * max(0.002, magnitude * 4.76837158e-7);
        radiance += visibleLocal(best, origin);
        // Condition on this hit. The tail probability is weight / total.
        if (tail.weight > 0.0) radiance += visibleLocal(tail, origin) * (total / tail.weight);
    }
    return radiance;
}

#ifdef RTGI_HYBRID
#include "rtgi_hybrid.glsl"
#endif

vec4 traceBounce(vec3 origin, vec3 dir, float emissionWeight, uint sampleIndex) {
    rayQueryEXT ray;
    rayQueryInitializeEXT(ray, world, cutoutFlags(cutouts()), surfaceMask(),
        origin, 0.0005, dir, ssgi.radius);
    traverseMasked(ray, cutouts());
    // A miss contributes sky visibility in the HDR pass. Never sample or
    // re-inject the camera image at a hit, including for off-screen objects.
    if (rayQueryGetIntersectionTypeEXT(ray, true) == gl_RayQueryCommittedIntersectionNoneEXT)
        return vec4(0.0);
    uint id = rayQueryGetIntersectionInstanceCustomIndexEXT(ray, true);
#ifdef RTGI_GUIDED
    if (characterHit(id) && !skinSurfaces()) return vec4(0,0,0,1);
#endif
    if (ssgi.strength <= 0.0) return vec4(0,0,0,1);
    Mesh mesh = meshes[id];
    uint index = 3u * rayQueryGetIntersectionPrimitiveIndexEXT(ray, true);
    Positions positions = Positions(mesh.positions);
    Indices indices = Indices(mesh.indices);
    uvec3 tri = uvec3(indices.v[index], indices.v[index + 1u], indices.v[index + 2u]);
    vec3 a = positionAt(positions, tri.x);
    mat4x3 transform = rayQueryGetIntersectionObjectToWorldEXT(ray, true);
    vec3 ab = transform * vec4(positionAt(positions, tri.y) - a, 0.0);
    vec3 ac = transform * vec4(positionAt(positions, tri.z) - a, 0.0);
    vec3 n = normalize(cross(ab, ac));
    if (dot(n, dir) > 0.0) n = -n;
    vec2 uv = rayQueryGetIntersectionBarycentricsEXT(ray, true);
    vec3 diffuse, emission;
    ddgiMaterial(id, tri, vec3(1.0 - uv.x - uv.y, uv), true, diffuse, emission);
    // DI already connects the camera surface to this indexed light.
    // Reflected light at this same hit and further cache hits remain valid.
    if (ddgiMaterials[id].emission.w < 0.0) emission = vec3(0);
    // Retire the primary query before outgoing() starts any shadow queries.
    float distanceToHit = rayQueryGetIntersectionTEXT(ray, true);
    vec3 point = origin + dir * distanceToHit;
#ifdef RTGI_CACHE
    if (cacheOnly()) emission = vec3(0);
#endif
#ifdef RTGI_GUIDED
    // Keep emission and the reflected term separate: only emission has a
    // second estimator. The emitter sample never changes visibility or sky.
    vec3 glow = (rtgiDebug() == 1u || rtgiDebug() == 2u) ? vec3(0) : limited(emission);
    vec3 bounce = rtgiDebug() == 3u ? vec3(0) : outgoing(point, n, diffuse, vec3(0), sampleIndex);
    vec3 reflected = min(limited(bounce), max(vec3(0), ssgi.viewAxes[2].w - glow));
#ifdef RTGI_RESTIR
    giOffer(point, n, dir, distanceToHit, id, index/3u, uv, reflected, sampleIndex);
#endif
#ifdef RTGI_HYBRID
    hybridHit(point,n,diffuse,sampleIndex);
#endif
    return vec4(glow * emissionWeight + reflected, 1);
#else
    vec3 value = outgoing(point, n, diffuse, emission, sampleIndex);
    float peak = max(value.r, max(value.g, value.b));
    float limit = ssgi.viewAxes[2].w;
    return vec4(value * (limit / max(limit, peak)), 1.0);
#endif
}

// Scramble an additive low-discrepancy sequence on the actual trace grid.
uint hashPixel(uint seed) {
    uint x = seed * 747796405u + 2891336453u;
    uint h = ((x >> ((x >> 28u) + 4u)) ^ x) * 277803737u;
    return (h >> 22u) ^ h;
}

vec2 sampleStart(uvec2 p) {
    // A bijection modulo 8 distributes each tile over all 64 strata. The
    // independent tile rotation and subcell jitter break up repeating edges.
    uvec2 tile = p >> 3u;
    uint rotation = hashPixel(tile.x + 65536u * tile.y);
    uint jitter = hashPixel(p.x + 65536u * p.y + 0x9e3779b9u);
    vec2 shift = vec2(rotation & 65535u, rotation >> 16u) / 65536.0;
    vec2 offset = vec2(jitter & 65535u, jitter >> 16u) / 65536.0;
    uvec2 cell = (3u * p + 2u * p.yx) & 7u;
    return fract(shift + (vec2(cell) + offset) * 0.125);
}

void main() {
    ivec2 pixel = ssgiFullPixel(ivec2(gl_FragCoord.xy));
    vec4 guide = surfaceGuide(pixel);
    vec3 v = reflectionViewPosition(ssgiUv(pixel), texelFetch(ssgiDepth, pixel, 0).r);
    mat3 toWorld = transpose(mat3(uScene.camera));
    vec3 geom = toWorld * cross(dFdx(v), dFdy(v));
    indirect = vec4(0);
    if (guide.w <= 0.0) {
#ifdef RTGI_HYBRID
        storeBounce(uvec4(0));
#endif
#ifdef RTGI_RESTIR
        giStore(giEmpty());
#endif
        return;
    }
    vec3 n = guide.xyz;
    geom = dot(geom, geom) > 1e-20 ? normalize(geom) : n;
    if (dot(geom, n) < 0.0) geom = -geom;
    if (dot(geom, n) < 0.75) geom = n;
    vec3 origin = uScene.cameraPos.xyz + toWorld * v + geom * ssgi.viewAxes[0].w;
    uint sampleFrame = ssgi.frame;
#ifdef RTGI_HYBRID
    hybridStart(pixel,guide);
#endif
#ifdef RTGI_GUIDED
    if (reuseSurface(pixel, guide, sampleFrame)) {
#ifdef RTGI_HYBRID
        hybridFinish(false);
#endif
#ifdef RTGI_RESTIR
        giCarry(pixel, guide);
#endif
        indirect.a = -1.0;
        return;
    }
    uint seed = hashPixel(pixelId() + ssgi.frame * 0x85ebca6bu);
#ifdef RTGI_RESTIR
    giStart(n, seed);
#endif
    vec4 proposal = ssgi.strength > 0.0 ? chooseEmitter(origin, n, seed) : vec4(0);
#endif
    // Keep the basis well conditioned on axis-aligned walls and floors.
    const vec3 diagonal = vec3(0.57735027);
    vec3 axis = abs(dot(n, diagonal)) < 0.94 ? diagonal : vec3(1,0,0);
    vec3 tangent = normalize(cross(axis, n));
    vec3 bitangent = cross(n, tangent);
    vec2 start = sampleStart(uvec2(gl_FragCoord.xy));
    int count = sampleCount();
    for (int i = 0; i < count; ++i) {
        uint index = sampleFrame * uint(count) + uint(i);
        vec2 xi = fract(start + float(index & 4095u) * vec2(0.754877666, 0.569840296));
        float phi = xi.y * 6.28318530718;
        // Cosine-weighted pdf cancels the receiver's Lambert factor.
        vec3 dir = sqrt(xi.x) * (cos(phi)*tangent + sin(phi)*bitangent) + sqrt(1.0-xi.x)*n;
        float emissionWeight = 1.0;
#ifdef RTGI_GUIDED
        emissionWeight = cosineWeight(max(dot(n, dir), 0.0), count, dir);
#endif
        indirect += traceBounce(origin, dir, emissionWeight, index);
    }
    indirect /= float(count);
#ifdef RTGI_RESTIR
    indirect.rgb += giCorrection(origin, pixel, guide);
    // The work view alone passes the source through the raw alpha channel.
    if (rtgiDebug() == 6u) indirect.a += 8.0 * float(giSource);
#endif
#ifdef RTGI_GUIDED
    indirect.rgb += sampleEmission(origin, n, proposal, count);
#ifdef RTGI_HYBRID
    hybridFinish(true);
#endif
    // Flags only travel across the raw pass. History stores unencoded sky.
    indirect.a += (animatedHit ? 2.0 : 0.0) + (emitterRay ? 4.0 : 0.0);
#endif
}
