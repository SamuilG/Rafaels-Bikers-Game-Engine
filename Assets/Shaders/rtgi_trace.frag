#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_buffer_reference_uvec2 : require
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

layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer Positions { float v[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer Indices { uint v[]; };

vec3 positionAt(Positions positions, uint vertex) {
    uint i = vertex * 3u;
    return vec3(positions.v[i], positions.v[i+1u], positions.v[i+2u]);
}

// LightingInputs exposes rigid instance data only. Both queries must keep
// the same mask even when reflections have added animated BLASes to the TLAS.
const uint rigidMask = 1u;
uvec2 cutouts() { return floatBitsToUint(ssgi.viewAxes[0].xy); }
bool sunBlocked(vec3 origin, vec3 dir) {
    rayQueryEXT shadow;
    // Only solid shadow casters and alpha-tested casters with a mask table.
    uint casters = 4u | (hasCutouts(cutouts()) ? 16u : 0u);
    rayQueryInitializeEXT(shadow, world, cutoutFlags(cutouts()) | gl_RayFlagsTerminateOnFirstHitEXT,
        casters, origin, 0.001, dir, 5000.0);
    traverseMasked(shadow, cutouts());
    return rayQueryGetIntersectionTypeEXT(shadow, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

// One diffuse bounce. Only the primary sun casts a secondary shadow so the
// worst case is two queries per sample even with all local lights enabled.
vec3 outgoing(vec3 point, vec3 n, vec3 diffuse, vec3 emission) {
    vec3 radiance = emission;
    if (!any(greaterThan(diffuse, vec3(0.0)))) return radiance;
    for (uint i = 0u; i < uScene.lightCount; ++i) {
        GpuLight light = uScene.lights[i];
        bool sun = light.position.w == 0.0;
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
            if ((ssgi.flags & 0x10000u) != 0u && sunBlocked(point + n * 0.002, l)) continue;
            factor *= cloudSunVisibility(uScene.atmosphere, point);
        }
        radiance += light.color.rgb * diffuse * (factor * 0.318309886);
    }
    return radiance;
}

vec4 traceBounce(vec3 origin, vec3 dir) {
    rayQueryEXT ray;
    rayQueryInitializeEXT(ray, world, cutoutFlags(cutouts()), rigidMask,
        origin, 0.0005, dir, ssgi.radius);
    traverseMasked(ray, cutouts());
    // A miss contributes sky visibility in the HDR pass. Never sample or
    // re-inject the camera image at a hit, including for off-screen objects.
    if (rayQueryGetIntersectionTypeEXT(ray, true) == gl_RayQueryCommittedIntersectionNoneEXT)
        return vec4(0.0);
    if (ssgi.strength <= 0.0) return vec4(0,0,0,1);
    uint id = rayQueryGetIntersectionInstanceCustomIndexEXT(ray, true);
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
    vec3 point = origin + dir * rayQueryGetIntersectionTEXT(ray, true);
    vec3 value = outgoing(point, n, diffuse, emission);
    float peak = max(value.r, max(value.g, value.b));
    float limit = ssgi.viewAxes[2].w;
    return vec4(value * (limit / max(limit, peak)), 1.0);
}

// Independently scramble an additive low-discrepancy sequence at each pixel.
uint hashPixel(uint seed) {
    uint x = seed * 747796405u + 2891336453u;
    uint h = ((x >> ((x >> 28u) + 4u)) ^ x) * 277803737u;
    return (h >> 22u) ^ h;
}

void main() {
    ivec2 pixel = ssgiFullPixel(ivec2(gl_FragCoord.xy));
    vec4 guide = surfaceGuide(pixel);
    vec3 v = reflectionViewPosition(ssgiUv(pixel), texelFetch(ssgiDepth, pixel, 0).r);
    mat3 toWorld = transpose(mat3(uScene.camera));
    vec3 geom = toWorld * cross(dFdx(v), dFdy(v));
    indirect = vec4(0);
    if (guide.w <= 0.0) return;
    vec3 n = guide.xyz;
    geom = dot(geom, geom) > 1e-20 ? normalize(geom) : n;
    if (dot(geom, n) < 0.0) geom = -geom;
    if (dot(geom, n) < 0.75) geom = n;
    vec3 origin = uScene.cameraPos.xyz + toWorld * v + geom * ssgi.viewAxes[0].w;
    vec3 axis = abs(n.z) < 0.999 ? vec3(0,0,1) : vec3(1,0,0);
    vec3 tangent = normalize(cross(axis, n));
    vec3 bitangent = cross(n, tangent);
    uint scramble = hashPixel(uint(pixel.x) + 65536u * uint(pixel.y));
    vec2 start = vec2(scramble & 65535u, scramble >> 16u) / 65536.0;
    int count = sampleCount();
    for (int i = 0; i < count; ++i) {
        uint index = ssgi.frame * uint(count) + uint(i);
        vec2 xi = fract(start + float(index & 4095u) * vec2(0.754877666, 0.569840296));
        float phi = xi.y * 6.28318530718;
        // Cosine-weighted pdf cancels the receiver's Lambert factor.
        vec3 dir = sqrt(xi.x) * (cos(phi)*tangent + sin(phi)*bitangent) + sqrt(1.0-xi.x)*n;
        indirect += traceBounce(origin, dir);
    }
    indirect /= float(count);
}
