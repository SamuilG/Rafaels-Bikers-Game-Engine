#ifndef STEER_REFLECTION_HIT_GLSL
#define STEER_REFLECTION_HIT_GLSL
#include "ray_cutout.glsl"

#ifdef DDGI_PROBE_SET
#include "ddgi_reflection.glsl"
#endif

// Instance custom indices address both tables in the same TLAS order.
struct ReflectionMesh { uvec2 positions, indices, entity; uint material, skinVertices; };
layout(std430, set = 1, binding = 1) readonly buffer ReflectionMeshes { ReflectionMesh reflectionMeshes[]; };
layout(std430, set = 1, binding = 5) readonly buffer ReflectionTexels { uvec2 ddgiTexels[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer ReflectionPositions { float v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer ReflectionIndices { uint v[]; };
#define DDGI_MATERIAL_SET 1
#include "ddgi_material.glsl"
#undef DDGI_MATERIAL_SET

vec3 reflectionVertex(ReflectionPositions positions, uint i) {
    uint offset = 3u * i;
    return vec3(positions.v[offset], positions.v[offset + 1u], positions.v[offset + 2u]);
}

// The TLAS may contain animated casters for contact shadows alone.
uint reflectionMask() { return (pc.mode.z & 64u) != 0u ? 0x03u : 0x01u; }

// A reflected hit can be outside every camera shadow cascade. Only the primary
// light gets a visibility query, terminating as soon as an occluder is found.
bool reflectionOccluded(vec3 point, vec3 n, vec3 dir, float distanceToLight) {
    float bias = max(0.002, dot(abs(point), vec3(4.0e-7)));
    if (distanceToLight <= 2.0 * bias) return false;
    rayQueryEXT shadow;
    rayQueryInitializeEXT(shadow, world, cutoutFlags(pc.cutouts) | gl_RayFlagsTerminateOnFirstHitEXT,
        reflectionMask(), point + n * bias, 0.001, dir, distanceToLight - bias);
    traverseMasked(shadow, pc.cutouts);
    return rayQueryGetIntersectionTypeEXT(shadow, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

#ifdef REFLECTION_QUALITY
#include "reflection_surface.glsl"
#endif

vec3 reflectionHit(uint id, uint prim, vec2 bary, mat4x3 transform, vec3 point, vec3 viewDir
#ifdef REFLECTION_QUALITY
                   , mat3 normalMatrix, float footprint, out float skinMotion
#endif
                   ) {
    ReflectionMesh mesh = reflectionMeshes[id];
    ReflectionIndices indices = ReflectionIndices(mesh.indices);
    ReflectionPositions positions = ReflectionPositions(mesh.positions);
    uint k = 3u * prim;
    uvec3 tri = uvec3(indices.v[k], indices.v[k + 1u], indices.v[k + 2u]);
#ifdef REFLECTION_QUALITY
    skinMotion = -1.0;
    // The same triangle and barycentrics identify the point on the previous
    // skeleton even when the limb has moved completely outside the viewport.
    if (mesh.skinVertices != 0u) {
        uvec3 d = tri + 2u * mesh.skinVertices;
        vec3 delta = (1.0 - bary.x - bary.y) * reflectionVertex(positions, d.x) +
            bary.x * reflectionVertex(positions, d.y) + bary.y * reflectionVertex(positions, d.z);
        skinMotion = length(transform * vec4(delta, 0.0));
    }
#endif
    vec3 a = reflectionVertex(positions, tri.x);
    vec3 ab = transform * vec4(reflectionVertex(positions, tri.y) - a, 0.0);
    vec3 ac = transform * vec4(reflectionVertex(positions, tri.z) - a, 0.0);
    vec3 n = cross(ab, ac);
    if (dot(n, n) < 1.0e-20) return vec3(0.0);
    n = normalize(n);
    if (dot(n, viewDir) < 0.0) n = -n;

    vec4 base, glow;
#ifdef REFLECTION_QUALITY
    vec3 geometricNormal = n;
    // skinned.vert transforms each vertex normal by mat3(root * pose).
    if (mesh.skinVertices != 0u) normalMatrix = mat3(transform);
    readReflectionSurface(id, tri, vec3(1.0 - bary.x - bary.y, bary), normalMatrix, ab, ac, footprint, n, base, glow);
    if (dot(n, viewDir) <= 0.0) n = geometricNormal;
    vec4 dielectric = ddgiMaterials[id].dielectric;
#else
    readRayMaterial(id, tri, vec3(1.0 - bary.x - bary.y, bary), base, glow);
    vec3 geometricNormal = n;
    vec4 dielectric = vec4(vec3(PBR_DEFAULT_F0), 1.0);
#endif
    float roughness = clamp(glow.a, 0.02, 1.0);
    float metal = base.a;
    vec4 f = pbrFresnelTerms(base.rgb, metal, dielectric);
    float nv = clamp(dot(n, viewDir), 0.0001, 1.0);
    vec2 dfg = textureLod(uBrdfLut, vec2(nv, roughness), 0.0).rg;
    vec3 compensation = pbrEnergyCompensation(f.rgb, dfg);
    vec3 result = glow.rgb;
    if (uScene.iblEnabled != 0u) {
        // Without world probes there is no screen-space sky visibility for
        // an offscreen point. Use diffuse IBL for that case.
#ifdef DDGI_PROBE_SET
        if (!traceSky())
#endif
        {
            vec3 sky = textureLod(uDiffuseEnvironment, environmentDirection(n, uScene.iblParams.w), 0.0).rgb;
            result += environmentColor(sky, uScene.environmentTint) * base.rgb *
                pbrDiffuseIblWeight(f, metal, roughness, nv) * uScene.iblParams.x * uScene.iblParams.y;
        }
        result += pbrSampleSpecularEnvironment(reflect(-viewDir, n), roughness) *
            pbrSpecularIblResponse(f, dfg, compensation) * uScene.iblParams.x * uScene.iblParams.z;
    }

#ifdef DDGI_PROBE_SET
    result += ddgiReflectionIndirect(point, n, viewDir, base.rgb, f, metal, roughness, 1.0);
#endif

    // No pixel derivatives at the ray hit. Widen very sharp direct highlights
    // slightly to limit single-sample spikes while retaining the IBL roughness.
    float alpha = pbrAlpha(max(roughness, 0.1));
    for (uint i = 0u; i < uScene.lightCount; ++i) {
        GpuLight light = uScene.lights[i];
        bool directional = light.position.w == 0.0;
        vec3 toLight = directional ? light.position.xyz : light.position.xyz - point;
        float d = length(toLight);
        if (d < 0.0001 || (!directional && d >= light.direction.w)) continue;
        vec3 l = toLight / d;
        float nl = clamp(dot(n, l), 0.0, 1.0);
        if (nl <= 0.0) continue;
        float falloff = directional ? 1.0 : 1.0 - d / light.direction.w;
        float gain = nl * falloff * falloff * light.color.a;
        if (light.position.w == 2.0) {
            float theta = dot(-l, normalize(light.direction.xyz));
            gain *= clamp((theta - light.params.y) / max(0.00001, light.params.x - light.params.y), 0.0, 1.0);
        }
        if (gain <= 0.0) continue;
        if (i == 0u) {
            if (reflectionOccluded(point, geometricNormal, l, directional ? 5000.0 : d)) continue;
            if (directional && uScene.atmosphere.sun.w > 0.0)
                gain *= cloudSunVisibility(uScene.atmosphere, point);
        }
        vec3 h = l + viewDir;
        h = dot(h, h) > 1.0e-10 ? normalize(h) : n;
        float vh = clamp(dot(viewDir, h), 0.0, 1.0);
        vec3 F = f.rgb + (f.a - f.rgb) * pow(1.0 - vh, 5.0);
        float scatter = 2.0 * roughness * vh * vh - 0.5;
        vec3 diffuse = base.rgb * (1.0 - F) * ((1.0 - metal) / PBR_PI) *
            (1.0 + scatter * pow(1.0 - nl, 5.0)) * (1.0 + scatter * pow(1.0 - nv, 5.0));
        vec3 specular = D_GGX(alpha, dot(n, h)) * V_SmithGGXCorrelated(alpha, nv, nl) *
            F * compensation * light.params.z;
        result += (diffuse + specular) * light.color.rgb * gain;
    }
    return clamp(result, 0.0, 65504.0);
}
#endif
