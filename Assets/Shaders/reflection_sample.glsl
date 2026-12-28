// The same 8-byte record accompanies the raw sample and both history images.
// x = positive view depth (FP16), octahedral world normal (SNORM8x2).
// y = source corner (2), log hit distance (9), roughness (6), hit key (9), age (6).
// Zero depth marks a skipped cell. Zero distance marks a traced miss. A black
// surface hit still has nonzero distance and must replace the receiver's IBL.
struct SampleGeometry {
    vec3 n;
    float z;
    float rough;
    uint corner;
    uint range;
    uint key;
    uint age;
};

// When skins are present the 9-bit key distinguishes rigid hits from
// skinned instance + motion class, without another history attachment.
bool hasSkins() { return (pc.mode.z & 64u) != 0u; }
bool skinHit(SampleGeometry s) { return hasSkins() && (s.key & 256u) != 0u; }
uint skinSpeed(SampleGeometry s) { return skinHit(s) ? (s.key >> 6u) & 3u : 0u; }

vec2 octFold(vec2 xy) {
    return (1.0 - abs(xy.yx)) * mix(vec2(-1), vec2(1), greaterThanEqual(xy, vec2(0)));
}

// The guide has just six roughness bits. Keep stochastic rays on the
// glossy side of the threshold, even when the closest code is a mirror.
// Otherwise the filter can reject valid GGX hits every other frame.
uint guideRoughnessCode(float roughness) {
    float code = round(clamp(roughness, 0.0, 1.0) * 63.0);
    if (stabilizedGgx()) {
        float lastMirror = floor(pc.filterParams.x * 63.0);
        code = roughness <= pc.filterParams.x ? min(code, lastMirror) : max(code, lastMirror + 1.0);
    }
    return uint(code);
}

uvec2 packGeometry(Receiver r, int corner, float distanceToHit, uint key) {
    vec3 n = r.normal / dot(abs(r.normal), vec3(1.0));
    vec2 oct = n.z < 0.0 ? octFold(n.xy) : n.xy;
    uint depth = packHalf2x16(vec2(clamp(-reflectionViewZ(r.depth), 0.0001, 65504.0), 0.0));
    uint code = distanceToHit > 0.0 ?
        1u + uint(round(510.0 * log2(1.0 + distanceToHit) / log2(1.0 + pc.trace.y))) : 0u;
    uint rough = guideRoughnessCode(r.roughness);
    return uvec2(depth | (packSnorm4x8(vec4(oct, 0, 0)) << 16u),
        uint(corner) | (min(511u, code) << 2u) | (rough << 11u) | ((key & 511u) << 17u));
}

SampleGeometry unpackGeometry(uvec2 data) {
    vec2 oct = unpackSnorm4x8(data.x >> 16u).xy;
    vec3 n = vec3(oct, 1.0 - dot(abs(oct), vec2(1.0)));
    if (n.z < 0.0) n.xy = octFold(n.xy);
    return SampleGeometry(normalize(n), unpackHalf2x16(data.x & 65535u).x,
        float((data.y >> 11u) & 63u) / 63.0, data.y & 3u, (data.y >> 2u) & 511u,
        (data.y >> 17u) & 511u, data.y >> 26u);
}

float hitFraction(uint code) { return float(max(1u, code) - 1u) / 510.0; }
float hitLength(uint code) { return exp2(hitFraction(code) * log2(1.0 + pc.trace.y)) - 1.0; }

vec3 sampleOffset(ivec2 cell, SampleGeometry s) {
    vec2 pixel = vec2(receiverPixel(cell, int(s.corner))) + 0.5;
    vec2 ndc = pixel * (2.0 / vec2(textureSize(depthMap, 0))) - 1.0;
    mat4 p = uScene.projection;
    vec2 slope = (ndc + p[2].xy) / vec2(p[0][0], p[1][1]);
    return transpose(mat3(uScene.camera)) * (vec3(slope, -1.0) * s.z);
}

float glossyAmount(float roughness) {
    if ((pc.mode.z & 1u) == 0u) return 0.0;
    return smoothstep(pc.filterParams.x, pc.filterParams.x + 0.08, roughness);
}

// Split partial screen confidence between the temporal estimate and the
// live full-resolution image. Use the same quantized roughness at resolve.
float screenHistoryShare(float roughness) {
    float blend = float((pc.mode.z >> 8u) & 255u) / 255.0;
    float gloss = glossyAmount(roughness);
    return blend * smoothstep(0.0, 0.5, gloss) * (1.0 - step(1.0, gloss));
}
