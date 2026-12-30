// Shared probe and reflection surface data for rigid and skinned mesh hits.
struct DdgiMaterial {
    vec4 baseMetallic;
    vec4 emission;
    uvec2 texcoords;
    uint firstTexel;
    float roughness;
#ifdef REFLECTION_QUALITY
    uvec2 normals;
    float normalScale, alphaCutoff;
    uvec4 maps;
    vec4 dielectric;
#endif
};

#ifndef DDGI_MATERIAL_SET
#define DDGI_MATERIAL_SET 0
#endif
layout(std430, set = DDGI_MATERIAL_SET, binding = 4) readonly buffer DdgiMaterials { DdgiMaterial ddgiMaterials[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer DdgiUv { float v[]; };

vec2 ddgiReadUv(DdgiUv stream, uint i) {
    return vec2(stream.v[2u * i], stream.v[2u * i + 1u]);
}

uvec2 ddgiReadTexel(uint first, ivec2 p) {
    // Wrap both axes like the main material sampler.
    uvec2 xy = uvec2(p) & 15u;
    return ddgiTexels[first + xy.x + 16u * xy.y];
}

vec4 ddgiBilinear(uvec4 taps, vec2 f) {
    return mix(mix(unpackUnorm4x8(taps.x), unpackUnorm4x8(taps.y), f.x),
               mix(unpackUnorm4x8(taps.z), unpackUnorm4x8(taps.w), f.x), f.y);
}

void readRayMaterial(uint index, uvec3 vertexIndices, vec3 bary, out vec4 baseMetallic, out vec4 emissionRoughness) {
    DdgiMaterial mat = ddgiMaterials[index];
    baseMetallic = mat.baseMetallic;
    emissionRoughness = vec4(mat.emission.rgb, mat.roughness);
    if (mat.firstTexel != 0u) {
        DdgiUv stream = DdgiUv(mat.texcoords);
        vec2 uv = bary.x * ddgiReadUv(stream, vertexIndices.x)
                + bary.y * ddgiReadUv(stream, vertexIndices.y)
                + bary.z * ddgiReadUv(stream, vertexIndices.z);
        if (any(isnan(uv)) || any(isinf(uv))) uv = vec2(0.0);
        vec2 p = fract(uv) * 16.0 - 0.5;
        ivec2 cell = ivec2(floor(p));
        uvec2 a = ddgiReadTexel(mat.firstTexel, cell);
        uvec2 b = ddgiReadTexel(mat.firstTexel, cell + ivec2(1, 0));
        uvec2 c = ddgiReadTexel(mat.firstTexel, cell + ivec2(0, 1));
        uvec2 d = ddgiReadTexel(mat.firstTexel, cell + ivec2(1, 1));
        baseMetallic *= ddgiBilinear(uvec4(a.x, b.x, c.x, d.x), fract(p));
        emissionRoughness *= ddgiBilinear(uvec4(a.y, b.y, c.y, d.y), fract(p));
    }
    baseMetallic = clamp(baseMetallic, 0.0, 1.0);
}

void ddgiMaterial(uint index, uvec3 vertexIndices, vec3 bary, bool unified, out vec3 diffuse, out vec3 emissive) {
    vec4 base, glow;
    readRayMaterial(index, vertexIndices, bary, base, glow);
    diffuse = base.rgb * (1.0 - base.a);
    if (unified) {
        // Same Lambertian source as PBR_GI_SOURCE. Apply F0 once per
        // diffuse scattering event, leaving emitted radiance untouched.
        // An independently sampled source stores -(RGB8 + 1). Only its
        // first connection to the viewer is owned by the direct pass.
        float f0 = ddgiMaterials[index].emission.w;
        vec3 dielectric = unpackUnorm4x8(uint(f0 < 0.0 ? -1.0 - f0 : f0)).rgb;
        diffuse *= 1.0 - mix(dielectric, base.rgb, base.a);
    }
    emissive = glow.rgb;
}
