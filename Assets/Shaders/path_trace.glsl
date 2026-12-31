#include "pbr_common.glsl"
#include "environment.glsl"
#include "pbr_scene.glsl"
#include "pbr_specular_ibl.glsl"
#ifdef PATH_SCENE_MATCH
#define SUN_VIEW_SET 2
#define SUN_VIEW_BINDING 0
#include "sun_view.glsl"
#include "sky_background.glsl"
layout(set=2, binding=1) uniform samplerCube backgroundCube;
#endif

layout(push_constant) uniform TraceParameters {
    mat4 transform;
    vec4 filterParams;
    uvec4 mode; // accumulated samples, fresh samples, secondary segments, output channel
    uvec2 cutouts;
    uint emitterCount, seed;
#ifdef PATH_SCENE_MATCH
    vec4 gains; // bounced diffuse, diffuse sky, specular sky, emissive lighting
#endif
} pc;

layout(set=1, binding=0) uniform accelerationStructureEXT world;
layout(set=1, binding=2) uniform sampler2D previousMean;
// World vertices, area, normalized CDF, selection probability, TLAS/primitive IDs.
struct LightTriangle { vec4 a, b, c; uvec4 meta; };
layout(std430, set=1, binding=6) readonly buffer Lights { LightTriangle emitters[]; };
layout(location=0) out vec4 sceneColor;
layout(location=1) out vec4 history;
layout(location=2) out vec4 brightColor;

// Reuse the indexed material layout and GGX VNDF sampler. No raster
// lighting, IBL response approximation or probe feedback is added here.
#include "reflection_hit.glsl"
bool stabilizedGgx() { return false; }
#include "reflection_ggx.glsl"
#ifdef PATH_SCENE_MATCH
#include "path_layers.glsl"
#endif
#include "path_bsdf.glsl"

const float farDistance = 5000.;
float unitFloat(uint x) { return float(x >> 8u) * (1. / 16777216.); }

// Independent per-pixel rotations of integer Weyl sequences. Address every
// dimension by absolute sample index, independent of batching and debug view.
vec3 sequence(uint pixel, uint sampleId, uint stream) {
    uint key = reflectionHash(pixel ^ (stream * 0x9e3779b9u));
    uvec3 shift = uvec3(reflectionHash(key), reflectionHash(key ^ 0x63d83595u),
                        reflectionHash(key ^ 0xb5297a4du));
    // Do not reuse the three first-bounce slopes at later vertices. A
    // shared per-path slope would lock successive directions together.
    if (stream == 0u)
        shift += sampleId * uvec3(3518319155u, 2882110345u, 2360945575u);
    else {
        uint i = sampleId * 0x85ebca6bu;
        shift = uvec3(reflectionHash(shift.x ^ i), reflectionHash(shift.y ^ i), reflectionHash(shift.z ^ i));
    }
    return vec3(shift >> 8u) * (1. / 16777216.);
}

uvec3 triangleIndices(ReflectionMesh mesh, uint prim) {
    ReflectionIndices indices = ReflectionIndices(mesh.indices);
    uint k = prim * 3u;
    return uvec3(indices.v[k], indices.v[k+1u], indices.v[k+2u]);
}

// Project a hit on a smooth triangle onto its three vertex tangent planes.
// Only use the convex displacement for analytic-light shadow rays. The actual
// intersection, path geometry, MIS distances and camera depth stay unchanged.
float tangentLift(vec3 p, vec3 n, vec3 g) {
    float n2 = dot(n,n);
    if (n2 < 1e-12) return 0.;
    n *= inversesqrt(n2);
    return max(0., dot(p,n) * dot(g,n));
}

Surface surfaceAt(rayQueryEXT query, uint id, uint prim, vec3 v, float footprint,
                  out vec3 emission, out float shadowLift) {
    ReflectionMesh mesh = reflectionMeshes[id];
    uvec3 tri = triangleIndices(mesh, prim);
    ReflectionPositions p = ReflectionPositions(mesh.positions);
    mat3 transform = mat3(rayQueryGetIntersectionObjectToWorldEXT(query, true));
    vec3 a = reflectionVertex(p, tri.x);
    vec3 ab = transform * (reflectionVertex(p, tri.y) - a);
    vec3 ac = transform * (reflectionVertex(p, tri.z) - a);
    vec3 g = normalize(cross(ab, ac));
    if (dot(g, v) < 0.) g = -g;
    mat3 normalMatrix = mesh.skinVertices != 0u ? transform :
        transpose(mat3(rayQueryGetIntersectionWorldToObjectEXT(query, true)));
    vec2 b = rayQueryGetIntersectionBarycentricsEXT(query, true);
    shadowLift = 0.;
    uvec2 normals = ddgiMaterials[id].normals;
    if (any(notEqual(normals, uvec2(0)))) {
        ReflectionPositions stream = ReflectionPositions(mesh.skinVertices != 0u ? mesh.positions : normals);
        uvec3 i = tri + mesh.skinVertices;
        vec3 hit = ab * b.x + ac * b.y;
        float lift = (1. - b.x - b.y) * tangentLift(-hit, normalMatrix * reflectionVertex(stream, i.x), g)
            + b.x * tangentLift(ab - hit, normalMatrix * reflectionVertex(stream, i.y), g)
            + b.y * tangentLift(ac - hit, normalMatrix * reflectionVertex(stream, i.z), g);
        // A half step approximates the curved surface between tangent planes.
        // Bound the deviation on coarse or badly welded meshes.
        shadowLift = min(.5 * lift, min(.04, .1 * min(length(ab), length(ac))));
    }
    vec3 n = g;
    vec4 base, glow;
    readReflectionSurface(id, tri, vec3(1. - b.x - b.y, b), normalMatrix, ab, ac, footprint, n, base, glow);
    if (dot(n, v) <= .00001) n = g;
    emission = glow.rgb;
#ifdef PATH_SCENE_MATCH
    vec4 dielectric = ddgiMaterials[id].dielectric;
    float ao = pathBaseMaps(id, tri, ab, ac, b, footprint, dielectric);
    Surface s = makeSurface(n, g, v, base, dielectric, clamp(glow.a, .02, 1.));
    s.occlusion = ao;
    if (pathHasLayers) s.layer = pathLayerAt(id, tri, ab, ac, n, b, footprint, v, normalMatrix);
    return s;
#else
    return makeSurface(n, g, v, base, ddgiMaterials[id].dielectric, clamp(glow.a, 0., 1.));
#endif
}

// Analytic lights are delta distributions. A weighted draw from all valid
// lights keeps the cost at one visibility test without discarding dim lights.
vec3 directLights(Surface s, vec3 point, vec3 origin, uint randomKey, float lift) {
    if (lift > 0.) {
        origin += s.geometric * lift;
        // Visibility from the lifted surface still tests the real triangles.
        s.geometric = s.n;
    }
    vec3 selected = vec3(0.), direction = vec3(0.);
    float distanceToLight = 0., sum = 0., chosen = 0., shadowMode = 0.;
    for (uint i=0u; i<uScene.lightCount; ++i) {
        GpuLight light = uScene.lights[i];
        bool sun = light.position.w == 0.;
        vec3 delta = sun ? light.position.xyz : light.position.xyz - point;
        float d = length(delta);
        if (d <= .0001 || (!sun && d >= light.direction.w)) continue;
        vec3 l = delta / d;
        float attenuation = sun ? 1. : 1. - d / light.direction.w;
        float gain = light.color.w * attenuation * attenuation;
        if (light.position.w == 2.) {
            float angle = dot(-l, normalize(light.direction.xyz));
            gain *= clamp((angle - light.params.y) / max(.00001, light.params.x - light.params.y), 0., 1.);
        }
        if (sun && i == 0u) gain *= cloudSunVisibility(uScene.atmosphere, point);
        Scattering f = evaluateBsdf(s, l);
        vec3 value = (f.diffuse + f.specular * light.params.z) * light.color.rgb * gain;
        float weight = luminanceOf(value);
        if (weight <= 0.) continue;
        sum += weight;
        if (unitFloat(reflectionHash(randomKey + i)) * sum < weight) {
            selected = value;
            chosen = weight;
            direction = sun ? l : normalize(light.position.xyz - origin);
            distanceToLight = sun ? farDistance : length(light.position.xyz - origin);
            shadowMode = light.params.w;
        }
    }
    if (chosen <= 0. || distanceToLight <= .001) return vec3(0.);
    rayQueryEXT shadow;
    uint mask = localCasterMask(shadowMode, pc.cutouts, hasCutouts(pc.cutouts) ? 0x3cu : 0x0cu);
    rayQueryInitializeEXT(shadow, world, cutoutFlags(pc.cutouts) | gl_RayFlagsTerminateOnFirstHitEXT,
        mask, origin, .0005, direction, distanceToLight - .0005);
    traverseMasked(shadow, pc.cutouts);
    return rayQueryGetIntersectionTypeEXT(shadow, true) == gl_RayQueryCommittedIntersectionNoneEXT ?
        selected * (sum / chosen) : vec3(0.);
}

// Transform the area PDF to solid angle for both MIS techniques.
float lightPdf(LightTriangle lamp, vec3 dir, float d) {
    vec3 areaNormal = cross(lamp.b.xyz-lamp.a.xyz, lamp.c.xyz-lamp.a.xyz);
    float projectedArea = .5 * abs(dot(areaNormal, dir));
    return lamp.c.w * d * d / max(1e-20, projectedArea);
}

float emissionWeight(uint id, uint prim, vec3 dir, float d, float bsdfPdf) {
    // The CDF retains TLAS / primitive order, so a hit on an emissive
    // surface absent from the bounded light list keeps full weight.
    uint lo = 0u, hi = pc.emitterCount;
    while (lo < hi) {
        uint mid = (lo + hi) / 2u;
        uvec2 key = emitters[mid].meta.xy;
        if (key == uvec2(id, prim))
            return bsdfPdf / (bsdfPdf + lightPdf(emitters[mid], dir, d));
        if (key.x < id || (key.x == id && key.y < prim)) lo = mid + 1u;
        else hi = mid;
    }
    return 1.;
}

vec3 directEmitter(Surface s, vec3 origin, vec3 xi, bool continues, float cone, float pathLength) {
    uint lo = 0u, hi = pc.emitterCount;
    while (lo < hi) {
        uint mid = (lo + hi) / 2u;
        if (emitters[mid].b.w <= xi.z) lo = mid + 1u;
        else hi = mid;
    }
    if (lo >= pc.emitterCount) return vec3(0.);
    LightTriangle lamp = emitters[lo];
    float r = sqrt(xi.x);
    vec3 target = lamp.a.xyz * (1.-r) + r * mix(lamp.b.xyz, lamp.c.xyz, xi.y);
    vec3 delta = target - origin;
    float d = length(delta);
    if (d <= .0005 || d >= farDistance || lamp.c.w <= 0.) return vec3(0.);
    vec3 l = delta / d;
    Scattering f = evaluateBsdf(s, l);
    if (f.pdf <= 0.) return vec3(0.);
    rayQueryEXT query;
    rayQueryInitializeEXT(query, world, cutoutFlags(pc.cutouts), 3u, origin, .0005, l, d + max(.002, d*.00001));
    traverseMasked(query, pc.cutouts);
    if (rayQueryGetIntersectionTypeEXT(query, true) == gl_RayQueryCommittedIntersectionNoneEXT) return vec3(0.);
    uint id = rayQueryGetIntersectionInstanceCustomIndexEXT(query, true);
    uint prim = rayQueryGetIntersectionPrimitiveIndexEXT(query, true);
    if (uvec2(id, prim) != lamp.meta.xy) return vec3(0.);
    vec3 radiance;
    float unused;
    surfaceAt(query, id, prim, -l, cone * (pathLength+d), radiance, unused);
#ifdef PATH_SCENE_MATCH
    radiance *= pc.gains.w;
#endif
    // Balance heuristic divided by the sampling density. Only NEE samples
    // emitters at the last surface, where there is no BSDF continuation.
    return radiance * (f.diffuse + f.specular) / (lightPdf(lamp, l, d) + (continues ? f.pdf : 0.));
}

vec3 unproject(vec2 uv, float z) {
    vec4 p = pc.transform * vec4(uv, z, 1.);
    return p.xyz / p.w;
}

vec3 tracePath(ivec2 pixel, ivec2 size, uint sampleId, out float depth) {
    uint key = reflectionHash(uint(pixel.y*size.x + pixel.x) ^ pc.seed);
    vec2 rotation = vec2(key & 65535u, key >> 16u) / 65536.;
    vec2 jitter = sampleId == 0u ? vec2(.5) :
        fract(rotation + float(sampleId) * vec2(.754877666, .569840296));
    vec2 ndc = 2. * (vec2(pixel) + jitter) / vec2(size) - 1.;
    vec3 origin = unproject(ndc, 0.);
    vec3 dir = normalize(unproject(ndc, .5) - origin);
    float cone = 2. / max(1., abs(uScene.projection[1][1])*float(size.y));
    float distanceTraveled = 0., previousPdf = 0.;
    vec3 result = vec3(0.), throughput = vec3(1.);
    vec3 indirectMask = vec3(pc.mode.w == 0u ? 1. : 0.);
#ifdef PATH_SCENE_MATCH
    vec3 skyMask = vec3(1.);
    vec3 extraMask = vec3(0.);
#endif
    bool showDirect = pc.mode.w == 0u || pc.mode.w == 1u;
    bool showPrimary = pc.mode.w == 0u || pc.mode.w == 4u;
    depth = 1.;
    for (uint bounce=0u; bounce<=pc.mode.z; ++bounce) {
        rayQueryEXT query;
        rayQueryInitializeEXT(query, world, cutoutFlags(pc.cutouts), 3u, origin, .0005, dir, farDistance);
        traverseMasked(query, pc.cutouts);
        vec3 endpointMask = bounce == 0u ? vec3(showPrimary ? 1. : 0.) :
            (bounce == 1u ? vec3(showDirect ? 1. : 0.) : indirectMask);
        if (rayQueryGetIntersectionTypeEXT(query, true) == gl_RayQueryCommittedIntersectionNoneEXT) {
            if (bounce == 0u || uScene.iblEnabled != 0u) {
                vec3 uvw = environmentDirection(dir, uScene.iblParams.w);
#ifdef PATH_SCENE_MATCH
                if (bounce == 0u) {
                    // Use the presentation sky for the camera only. The solar disk
                    // must not light the scene a second time through environment rays.
                    vec3 disk = visibleSun(dir, cone);
                    vec3 visible = uScene.atmosphere.sun.w > 0. ?
                        skyRadiance(uScene.atmosphere, uScene.cameraPos.xyz, dir, cone, disk) :
                        textureLod(backgroundCube, uvw, 0.).rgb + disk;
                    result += endpointMask * environmentColor(visible, uScene.environmentTint)
                        * (uScene.iblParams.x * pc.filterParams.z);
                } else {
                    vec3 env = environmentColor(textureLod(uPrefilteredEnvironment, uvw, 0.).rgb, uScene.environmentTint);
                    result += throughput * env * uScene.iblParams.x *
                        (bounce == 1u ? endpointMask * skyMask : extraMask);
                }
#else
                vec3 sky = environmentColor(textureLod(uPrefilteredEnvironment, uvw, 0.).rgb, uScene.environmentTint);
                float gain = bounce == 0u ? pc.filterParams.z : 1.;
                result += throughput * endpointMask * sky * (uScene.iblParams.x * gain);
#endif
            }
            break;
        }
        float d = rayQueryGetIntersectionTEXT(query, true);
        distanceTraveled += d;
        vec3 point = origin + dir * d;
        if (bounce == 0u) {
            vec4 clip = uScene.projCam * vec4(point, 1.);
            depth = clamp(clip.z / clip.w, 0., 1.);
        }
        uint id = rayQueryGetIntersectionInstanceCustomIndexEXT(query, true);
        uint prim = rayQueryGetIntersectionPrimitiveIndexEXT(query, true);
        vec3 emission;
        float lift;
        Surface s = surfaceAt(query, id, prim, -dir, cone * distanceTraveled, emission, lift);
        if (any(greaterThan(emission, vec3(0.)))) {
            float w = bounce == 0u ? 1. : emissionWeight(id, prim, dir, d, previousPdf);
#ifdef PATH_SCENE_MATCH
            // Keep both MIS estimators on the same scale. Visible emission
            // itself remains authored material radiance.
            if (bounce != 0u) w *= pc.gains.w;
#endif
            result += throughput * endpointMask * w * emission;
        }
        float bias = max(.001, max(max(abs(point.x), abs(point.y)), abs(point.z)) * 4.76837158e-7);
        origin = point + s.geometric * bias;
        bool continues = bounce < pc.mode.z;
        uint randomKey = reflectionHash(key + 0x85ebca6bu*sampleId + 0xd1b54a35u*bounce);
        vec3 direct = directLights(s, point, origin, randomKey, lift);
        if (pc.emitterCount > 0u)
            direct += directEmitter(s, origin, sequence(key, sampleId, 2u*bounce+1u), continues, cone, distanceTraveled);
#ifdef PATH_SCENE_MATCH
        // Keep the same gain for a secondary vertex's NEE and the BSDF
        // continuation hitting that emitter. Deeper surfaces have no
        // counterpart in a one-bounce GI solve, so don't boost that tail.
        if (bounce >= 2u) indirectMask = extraMask;
#endif
        result += throughput * direct * (bounce == 0u ? vec3(showDirect ? 1. : 0.) : indirectMask);
        if (!continues) break;
        dir = scatterDirection(s, sequence(key, sampleId, 2u*bounce));
        Scattering f = evaluateBsdf(s, dir);
        if (f.pdf <= 0.) break;
        vec3 total = f.diffuse + f.specular;
        // Split by the actual first-surface BSDF contributions, rather than
        // by the proposal that generated a shared direction. No debug view
        // changes throughput, path survival, or any subsequent sample.
#ifdef PATH_SCENE_MATCH
        if (bounce == 0u) {
            vec3 denom = max(total, vec3(1e-30));
            vec3 diffuse = f.diffuse / denom, specular = f.specular / denom;
            skyMask = (diffuse * pc.gains.y + specular * pc.gains.z) * s.occlusion;
            // Apply artistic gains once at the receiver, outside throughput,
            // MIS and roulette. Sky and light-source hits at depth one are direct.
            if (pc.mode.w != 0u && pc.mode.w != 2u) diffuse = vec3(0.);
            if (pc.mode.w != 0u && pc.mode.w != 3u) specular = vec3(0.);
            indirectMask = diffuse * pc.gains.x + specular;
            extraMask = diffuse * min(pc.gains.x, 1.) + specular;
        }
#else
        if (bounce == 0u && (pc.mode.w == 2u || pc.mode.w == 3u))
            indirectMask = (pc.mode.w == 2u ? f.diffuse : f.specular) / max(total, vec3(1e-30));
#endif
        throughput *= total / f.pdf;
        previousPdf = f.pdf;
        float peak = max(throughput.r, max(throughput.g, throughput.b));
        if (!(peak > 0.)) break;
        if (bounce >= 2u) {
            float survival = clamp(peak, .05, .95);
            if (unitFloat(reflectionHash(randomKey ^ 0xa511e9b3u)) >= survival) break;
            throughput /= survival;
        }
    }
    return result;
}

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    ivec2 size = ivec2(pc.filterParams.xy); // history can be a dummy on the first frame
    vec4 mean = vec4(0.,0.,0.,1.);
    if (pc.mode.x != 0u) mean = texelFetch(previousMean, pixel, 0);
    for (uint i=0u; i<pc.mode.y; ++i) {
        uint sampleId = pc.mode.x + i;
        float depth;
        vec3 radiance = tracePath(pixel, size, sampleId, depth);
        if (any(isnan(radiance)) || any(isinf(radiance))) radiance = vec3(0.);
        mean.rgb += (radiance - mean.rgb) / float(sampleId + 1u);
        // Preserve center-sample depth for overlays, even after convergence.
        if (sampleId == 0u) mean.a = depth;
    }
    history = mean;
    gl_FragDepth = mean.a;
    sceneColor = vec4(clamp(mean.rgb, 0., 65504.), 1.);
#ifdef PATH_SCENE_MATCH
    // The raster skybox leaves the bloom eligibility attachment clear.
    brightColor = vec4(mean.a < 1. ? 1. : 0., 0., 0., 1.);
#else
    brightColor = vec4(1.,0.,0.,1.);
#endif
}
