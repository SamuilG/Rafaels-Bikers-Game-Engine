#ifndef STEER_PBR_BLOOM_GLSL
#define STEER_PBR_BLOOM_GLSL
vec3 pbrBloom(vec3 finalColor) {
    float threshold = 1.0;
    vec3 bloomContrib = max(finalColor - vec3(threshold), vec3(0.0));

    // =========================================================
    // 【新增防闪烁 2】：Bloom 亮度钳制 (Karis Luminance Clamp)
    // 斩断那些在远距离因为单像素高频法线而产生的爆炸性高光
    // =========================================================
    float maxBloom = 5.0; // 允许进入 Bloom 的最大亮度倍数（可微调 2.0 ~ 5.0）
    float lum = dot(bloomContrib, vec3(0.2126, 0.7152, 0.0722)); // 计算真实感知亮度
    if (lum > maxBloom) {
        // 如果亮度超标，按比例整体压暗，保持颜色色相不变
        bloomContrib *= (maxBloom / lum);
    }

    return bloomContrib;
}
#endif
