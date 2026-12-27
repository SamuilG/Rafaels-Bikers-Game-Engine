// The raster image views supply sRGB decode, linear data maps and the same
// mip chains. A ray has no image-space derivatives, so estimate a footprint
// from the triangle's world/UV area ratio and the reflected pixel cone.
#ifdef REFLECTION_TEXTURES
layout(set=1,binding=17) uniform sampler surfaceSampler;
layout(set=1,binding=18) uniform texture2D surfaceMaps[];

vec4 sampleSurface(uint slot, vec2 uv, float radius) {
    uint index = slot - 1u;
    vec2 size = vec2(textureSize(sampler2D(surfaceMaps[nonuniformEXT(index)], surfaceSampler), 0));
    float extent = max(size.x, size.y);
    float level = log2(max(1.0, extent * max(radius, 1.0 / pc.filterParams.w)));
    return textureLod(sampler2D(surfaceMaps[nonuniformEXT(index)], surfaceSampler), uv, level);
}

bool acceptsCutout(uint id, uint prim, vec2 bary) {
    DdgiMaterial mat = ddgiMaterials[id];
    if (mat.alphaCutoff <= 0.0) return true;
    ReflectionIndices indices = ReflectionIndices(reflectionMeshes[id].indices);
    DdgiUv stream = DdgiUv(mat.texcoords);
    uint k = 3u * prim;
    vec2 uv = (1.0 - bary.x - bary.y) * ddgiReadUv(stream, indices.v[k]) +
        bary.x * ddgiReadUv(stream, indices.v[k + 1u]) + bary.y * ddgiReadUv(stream, indices.v[k + 2u]);
    return sampleSurface(mat.maps.x, uv, 0.0).a >= mat.alphaCutoff;
}
#endif

void readReflectionSurface(uint id, uvec3 tri, vec3 weights, mat3 normalMatrix,
                           vec3 ab, vec3 ac, float footprint,
                           inout vec3 n, out vec4 base, out vec4 glow) {
    DdgiMaterial mat = ddgiMaterials[id];
    vec3 face = n;
    if (any(notEqual(mat.normals, uvec2(0)))) {
        // Animated normals occupy the second float3 stream, after the
        // positions. Material descriptors stay immutable across pose changes.
        ReflectionMesh mesh = reflectionMeshes[id];
        ReflectionPositions stream = ReflectionPositions(mesh.skinVertices != 0u ? mesh.positions : mat.normals);
        uvec3 index = tri + mesh.skinVertices;
        vec3 na = reflectionVertex(stream, index.x), nb = reflectionVertex(stream, index.y);
        vec3 nc = reflectionVertex(stream, index.z);
        vec3 smoothN;
        if (mesh.skinVertices != 0u) {
            smoothN = weights.x * normalize(normalMatrix * na) + weights.y * normalize(normalMatrix * nb) +
                      weights.z * normalize(normalMatrix * nc);
        } else {
            smoothN = normalMatrix * (weights.x * na + weights.y * nb + weights.z * nc);
        }
        if (dot(smoothN, smoothN) > 1e-12) {
            n = normalize(smoothN);
            if (dot(n, face) < 0.0) n = -n;
        }
    }
#ifndef REFLECTION_TEXTURES
    readRayMaterial(id, tri, weights, base, glow);
#else
    base = mat.baseMetallic;
    glow = vec4(mat.emission.rgb, mat.roughness);
    if (any(notEqual(mat.maps, uvec4(0)))) {
        DdgiUv stream = DdgiUv(mat.texcoords);
        vec2 a = ddgiReadUv(stream, tri.x);
        vec2 b = ddgiReadUv(stream, tri.y) - a;
        vec2 c = ddgiReadUv(stream, tri.z) - a;
        vec2 uv = a + b * weights.y + c * weights.z;
        if (any(isnan(uv)) || any(isinf(uv))) uv = vec2(0);
        vec3 area = cross(ab, ac);
        float radius = footprint * sqrt(abs(b.x*c.y - b.y*c.x) / max(length(area), 1e-10));
        if (mat.maps.x != 0u) base.rgb *= sampleSurface(mat.maps.x, uv, radius).rgb;
        if (mat.maps.y != 0u) {
            vec2 mr = sampleSurface(mat.maps.y, uv, radius).bg;
            base.a *= mr.x;
            glow.a *= mr.y;
        }
        if (mat.maps.z != 0u) glow.rgb *= sampleSurface(mat.maps.z, uv, radius).rgb;
        if (mat.maps.w != 0u && mat.normalScale != 0.0) {
            vec3 local = sampleSurface(mat.maps.w, uv, radius).xyz * 2.0 - 1.0;
            local.xy *= mat.normalScale;
            // Match getNormalFromMap's screen-space winding and B = -cross(N,T).
            vec3 tangent = (ab * c.y - ac * b.y) * (dot(area, face) < 0.0 ? 1.0 : -1.0);
            tangent -= n * dot(n, tangent);
            if (dot(tangent, tangent) > 1e-16 && dot(local, local) > 1e-8) {
                vec3 t = normalize(tangent);
                n = normalize(mat3(t, -cross(n, t), n) * local);
            }
        }
    }
    base = clamp(base, 0.0, 1.0);
#endif
}
