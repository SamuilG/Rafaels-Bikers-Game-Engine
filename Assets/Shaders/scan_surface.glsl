#ifndef STEER_SCAN_SURFACE_GLSL
#define STEER_SCAN_SURFACE_GLSL

const float ScanRoundTag = 1.0;
const float ScanBillboardTag = 2.0;
const float ScanSurfaceTag = 3.0;
const uint ScanNormalBits = 11u;
const uint ScanNormalMask = (1u << ScanNormalBits) - 1u;
const float ScanNormalScale = float(ScanNormalMask >> 1u);

vec2 foldScanNormal(vec2 oct) {
    vec2 signs = mix(vec2(-1.0), vec2(1.0), greaterThanEqual(oct, vec2(0.0)));
    return (1.0 - abs(oct.yx)) * signs;
}

// The two octahedral coordinates fit in a float's exact integer range.
float packScanNormal(vec3 normal) {
    vec2 oct = normal.xy / (abs(normal.x) + abs(normal.y) + abs(normal.z));
    if (normal.z < 0.0) oct = foldScanNormal(oct);
    uvec2 quantized = uvec2(round(clamp(oct, -1.0, 1.0) * ScanNormalScale + ScanNormalScale));
    return ScanSurfaceTag + float(quantized.x | (quantized.y << ScanNormalBits));
}

vec3 unpackScanNormal(float tag) {
    uint bits = uint(tag - ScanSurfaceTag);
    vec2 oct = vec2(bits & ScanNormalMask, bits >> ScanNormalBits) / ScanNormalScale - 1.0;
    vec3 normal = vec3(oct, 1.0 - abs(oct.x) - abs(oct.y));
    if (normal.z < 0.0) normal.xy = foldScanNormal(normal.xy);
    return normalize(normal);
}

#endif
