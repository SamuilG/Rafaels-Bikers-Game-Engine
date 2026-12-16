#ifndef STEER_PBR_COMMON_GLSL
#define STEER_PBR_COMMON_GLSL

const float PBR_PI = 3.14159265359;
const float PBR_DEFAULT_F0 = 0.04;

// Extended pixels use a signed integer exactly representable by FP16 for
// their secondary RGB weights. Primary HDR quantities remain floating point.
float pbrPackRgb4(vec3 data) {
    vec3 code = round(clamp(data, 0.0, 1.0) * 15.0);
    return dot(code, vec3(1.0,16.0,256.0)) - 2048.0;
}
vec3 pbrUnpackRgb4(float packed) {
    uint bits = uint(packed + 2048.0);
    return vec3(uvec3(bits, bits >> 4u, bits >> 8u) & 15u) / 15.0;
}

// Dielectric RGB is the unweighted normal-incidence reflectance. The weight
// also scales the grazing term. Conductors keep the base color and F90 = 1.
vec4 pbrFresnelTerms(vec3 baseColor, float metalness, vec4 dielectric) {
    return mix(vec4(dielectric.rgb * dielectric.a, dielectric.a),
               vec4(baseColor, 1.0), metalness);
}

// Both the direct IBL lookup and the DDGI sky composite use this response.
vec3 pbrDiffuseIblWeight(vec4 fresnel, float metalness, float roughness, float NoV) {
    vec3 F0 = fresnel.rgb;
    vec3 kS = F0 + (max(vec3(fresnel.a * (1.0 - roughness)), F0) - F0) * pow(1.0 - NoV, 5.0);
    return (vec3(1.0) - kS) * (1.0 - metalness);
}

// GMaterial.r is AO. Encode four dielectric values in the remaining three
// FP16 channels. Unit weight keeps floating-point color and represents the
// legacy 4% exactly as 1.0. For variable weight each half holds a negative
// integer in [-2048,-1]: 8 bits of sqrt(F0) and 3 of the 9 weight bits.
vec3 pbrPackDielectric(vec4 dielectric) {
    if (dielectric.a == 1.0) return dielectric.rgb / PBR_DEFAULT_F0;
    uint weight = uint(round(dielectric.a * 511.0));
    uvec3 chunks = (uvec3(weight) >> uvec3(0, 3, 6)) & 7u;
    return -(1.0 + vec3(chunks * 256u) + round(sqrt(dielectric.rgb) * 255.0));
}

vec4 pbrUnpackDielectric(vec3 packed) {
    if (packed.x >= 0.0) return vec4(packed * PBR_DEFAULT_F0, 1.0);
    uvec3 code = uvec3(-packed - 1.0);
    uvec3 chunks = code >> 8u;
    uint weight = chunks.x | (chunks.y << 3u) | (chunks.z << 6u);
    vec3 root = vec3(code & 255u) / 255.0;
    return vec4(root * root, float(weight) / 511.0);
}

// Perceptual roughness is squared once. The same mapping is used for direct
// lighting, environment prefiltering and the DFG lookup table.
float pbrAlpha(float roughness) {
    return max(roughness * roughness, 0.001);
}

float D_GGX(float alpha, float NoH) {
    float a2 = alpha * alpha;
    NoH = clamp(NoH, 0.0, 1.0);
    float d = (1.0 - NoH * NoH) + a2 * NoH * NoH;
    return a2 / (PBR_PI * d * d);
}

// Visibility includes G / (4 * NoL * NoV); do not divide by that term again.
float V_SmithGGXCorrelated(float alpha, float NoV, float NoL) {
    float a2 = alpha * alpha;
    float gv = NoL * sqrt(NoV * NoV * (1.0 - a2) + a2);
    float gl = NoV * sqrt(NoL * NoL * (1.0 - a2) + a2);
    return 0.5 / max(gv + gl, 0.000001);
}

vec2 pbrHammersley(uint i, uint count) {
    return vec2(float(i) / float(count), float(bitfieldReverse(i)) * 2.3283064365386963e-10);
}

mat3 pbrBasis(vec3 N) {
    vec3 up = abs(N.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    vec3 T = normalize(cross(up, N));
    return mat3(T, cross(N, T), N);
}

vec3 pbrSampleGGX(vec2 xi, float alpha, vec3 N) {
    float phi = 2.0 * PBR_PI * xi.x;
    float cosTheta = sqrt((1.0 - xi.y) / (1.0 + (alpha * alpha - 1.0) * xi.y));
    float sinTheta = sqrt(max(1.0 - cosTheta * cosTheta, 0.0));
    return normalize(pbrBasis(N) * vec3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta));
}

// A+B is the single-scattering directional albedo for F=1. Reuse the
// matching DFG integration to restore missing microfacet multiple scattering.
vec3 pbrEnergyCompensation(vec3 F0, vec2 dfg) {
    float energy = clamp(dfg.x + dfg.y, 0.05, 1.0);
    return vec3(1.0) + F0 * (1.0 / energy - 1.0);
}
#endif
