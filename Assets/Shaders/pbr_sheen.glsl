// Directional albedo integrated over a uniformly sampled hemisphere using
// a 96 x 96 midpoint rule on (NoL, phi) for Charlie + Ashikhmin visibility.
// Rows: perceptual roughness, columns: NoV, both spaced by 1/8.
float sheenAlbedo(float cosine, float roughness) {
    const float lut[81] = float[](
        2.5699, 0.7719, 0.2750, 0.0896, 0.0246, 0.0052, 0.0007, 0.0000, 0.0000,
        2.5699, 0.7719, 0.2750, 0.0896, 0.0246, 0.0052, 0.0007, 0.0000, 0.0000,
        1.6692, 0.7483, 0.3946, 0.2041, 0.0989, 0.0428, 0.0153, 0.0037, 0.0002,
        1.1717, 0.6635, 0.4334, 0.2845, 0.1819, 0.1103, 0.0609, 0.0280, 0.0077,
        0.9375, 0.5958, 0.4314, 0.3165, 0.2296, 0.1616, 0.1078, 0.0650, 0.0313,
        0.8068, 0.5481, 0.4209, 0.3289, 0.2561, 0.1960, 0.1450, 0.1010, 0.0628,
        0.7263, 0.5146, 0.4102, 0.3336, 0.2716, 0.2189, 0.1727, 0.1313, 0.0935,
        0.6733, 0.4908, 0.4012, 0.3351, 0.2811, 0.2346, 0.1932, 0.1553, 0.1199,
        0.6367, 0.4734, 0.3939, 0.3353, 0.2873, 0.2458, 0.2085, 0.1740, 0.1415
    );
    vec2 grid = clamp(vec2(cosine, roughness), 0.0, 1.0) * 8.0;
    ivec2 p = min(ivec2(grid), ivec2(7));
    vec2 f = grid - vec2(p);
    int i = p.x + p.y * 9;
    return mix(mix(lut[i], lut[i+1], f.x), mix(lut[i+9], lut[i+10], f.x), f.y);
}

float charlie(float noH, float noL, float noV, float roughness) {
    float invAlpha = 1.0 / max(roughness * roughness, 0.025);
    float distribution = (2.0 + invAlpha) * pow(max(0.0, 1.0-noH*noH), invAlpha*0.5) / (2.0*PBR_PI);
    return distribution / max(4.0 * (noL + noV - noL * noV), 1e-5);
}
