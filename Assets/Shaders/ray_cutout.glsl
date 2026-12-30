// Shared alpha policy for ray-query triangles. Only MASK instances carry
// FORCE_NO_OPAQUE. All other triangles stay on hardware traversal, including
// solid instances of a mesh that is also used with a masked material.
struct Cutout {
    uvec2 indices, texcoords, alpha;
    uint dimensions; // width in the low 16 bits, height in the high bits
    float threshold; // cutoff divided by the effective base-color alpha
};
layout(buffer_reference, std430, buffer_reference_align=8) readonly buffer CutoutTable { Cutout masks[]; };
layout(buffer_reference, std430, buffer_reference_align=4) readonly buffer MaskIndices { uint indices[]; };
layout(buffer_reference, std430, buffer_reference_align=4) readonly buffer MaskUv { float values[]; };
layout(buffer_reference, std430, buffer_reference_align=4) readonly buffer MaskAlpha { uint packed[]; };

bool hasCutouts(uvec2 table) { return any(notEqual(table, uvec2(0))); }
// GpuLight.params.w == 3 identifies a point with LocalShadowExclusion.
// Replace the ordinary caster mask, never OR it back in: a linked actor
// keeps its normal caster bits for all other lights and visibility rays.
uint localCasterMask(float shadowMode, uvec2 table, uint ordinary) {
    return shadowMode == 3.0 ? (hasCutouts(table) ? 0xc0u : 0x40u) : ordinary;
}
uint cutoutFlags(uvec2 table) { return hasCutouts(table) ? 0u : gl_RayFlagsOpaqueEXT; }

vec2 maskCoord(MaskUv stream, uint vertex) {
    return vec2(stream.values[2u*vertex], stream.values[2u*vertex+1u]);
}
float maskTap(MaskAlpha pixels, uint index) {
    return unpackUnorm4x8(pixels.packed[index >> 2u])[index & 3u];
}
bool covered(uvec2 table, uint instance, uint primitive, vec2 bary) {
    Cutout mask = CutoutTable(table).masks[instance];
    if (mask.dimensions == 0u) return 1.0 >= mask.threshold;
    MaskIndices tri = MaskIndices(mask.indices);
    MaskUv coords = MaskUv(mask.texcoords);
    uint k = primitive * 3u;
    vec2 uv = (1.0 - bary.x - bary.y) * maskCoord(coords, tri.indices[k]) +
        bary.x * maskCoord(coords, tri.indices[k+1u]) + bary.y * maskCoord(coords, tri.indices[k+2u]);
    if (any(isnan(uv)) || any(isinf(uv))) return true;
    // Linear repeat at the same footprint for every ray type. Work in
    // unorm, even when the source color channels are stored as sRGB.
    uvec2 size = uvec2(mask.dimensions & 65535u, mask.dimensions >> 16u);
    vec2 p = fract(uv) * vec2(size) - 0.5;
    uvec2 a = uvec2(ivec2(floor(p)) + ivec2(size));
    a = mix(a, a - size, greaterThanEqual(a, size));
    uvec2 b = a + 1u;
    b = mix(b, uvec2(0u), equal(b, size));
    uint y0 = a.y * size.x, y1 = b.y * size.x;
    vec2 f = fract(p);
    MaskAlpha alpha = MaskAlpha(mask.alpha);
    float t0 = mix(maskTap(alpha, y0+a.x), maskTap(alpha, y0+b.x), f.x);
    float t1 = mix(maskTap(alpha, y1+a.x), maskTap(alpha, y1+b.x), f.x);
    return mix(t0, t1, f.y) >= mask.threshold;
}

// Rejected holes leave the query running so a deeper blocker can win.
// The caller overrides opacity for every query with a zero table.
void traverseMasked(rayQueryEXT ray, uvec2 table) {
    while (rayQueryProceedEXT(ray)) {
        if (rayQueryGetIntersectionTypeEXT(ray, false) == gl_RayQueryCandidateIntersectionTriangleEXT &&
            covered(table, rayQueryGetIntersectionInstanceCustomIndexEXT(ray, false),
                rayQueryGetIntersectionPrimitiveIndexEXT(ray, false),
                rayQueryGetIntersectionBarycentricsEXT(ray, false)))
            rayQueryConfirmIntersectionEXT(ray);
    }
}
