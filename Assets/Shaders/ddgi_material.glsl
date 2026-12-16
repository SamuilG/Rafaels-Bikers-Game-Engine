// DDGI surface data for opaque, rigid mesh hits.
struct DdgiMaterial {
    vec4 baseMetallic;
    vec4 emission;
    uvec2 texcoords;
    uint firstTexel;
    uint padding;
};

layout(std430, set = 0, binding = 4) readonly buffer DdgiMaterials { DdgiMaterial ddgiMaterials[]; };
layout(std430, set = 0, binding = 5) readonly buffer DdgiTexels { uvec2 ddgiTexels[]; };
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

void ddgiMaterial(uint index, uvec3 vertexIndices, vec3 bary, out vec3 diffuse, out vec3 emissive) {
    DdgiMaterial mat = ddgiMaterials[index];
    vec4 base = mat.baseMetallic;
    emissive = mat.emission.rgb;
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
        base *= ddgiBilinear(uvec4(a.x, b.x, c.x, d.x), fract(p));
        emissive *= ddgiBilinear(uvec4(a.y, b.y, c.y, d.y), fract(p)).rgb;
    }
    diffuse = clamp(base.rgb, 0.0, 1.0) * (1.0 - clamp(base.a, 0.0, 1.0));
}
