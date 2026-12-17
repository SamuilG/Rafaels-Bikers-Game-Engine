#version 450
#extension GL_GOOGLE_include_directive : require
#include "tonemap.glsl"
#include "lens_flare.glsl"

layout(location = 0) in vec2 v2fTexCoord;

layout(set = 0, binding = 0) uniform sampler2D uSceneTexture; 
layout(set = 0, binding = 1) uniform sampler2D uBloomBlur;    

layout(set = 0, binding = 2) uniform UMosaic {
    int mosaicOn;
    float mosaicSize;
} uMosaic;

layout(set = 0, binding = 3) uniform sampler2D uSsrColor;

// ==========================================
// 接收来自 C++ Binding 4 的 SSAO 贴图
// ==========================================
layout(set = 0, binding = 4) uniform sampler2D uSsaoMap; 

layout(location = 0) out vec4 oColor;

layout(push_constant) uniform BloomParams {
    float exposure;
    float bloomStrength;
    float editorBackdrop;
    float srgbOutput;
    vec4 acesCurve;
    vec4 acesOptions; // E, enabled, padding
} params;

vec3 displayToneMap(vec3 hdr) {
    return params.acesOptions.y > 0.5 ? toneMapAces(hdr, params.acesCurve, params.acesOptions.x)
        : clamp(hdr, 0.0, 1.0);
}

void main() {
    vec2 uv = v2fTexCoord;
    if (uMosaic.mosaicOn == 1) {
        ivec2 coord = ivec2(gl_FragCoord.xy);
        coord.x -= coord.x % 5;
        coord.y -= coord.y % 3;
        vec2 texSize = vec2(textureSize(uSceneTexture, 0));
        uv = vec2(coord) / texSize;
    }
    
    vec4 sceneSample = texture(uSceneTexture, uv);
    vec3 bloom = params.bloomStrength > 0.0 ? texture(uBloomBlur, uv).rgb * params.bloomStrength : vec3(0.0);
    float coverage = params.editorBackdrop > 0.5 ? clamp(sceneSample.a, 0.0, 1.0) : 1.0;
    vec3 backdrop = vec3(0.0);
    // The editor clears only empty background pixels to zero alpha, and omits
    // the main skybox. Apply the neutral surface after scene tone mapping so
    // exposure/SSAO cannot tint the paper backdrop. Matches EditorTheme.hpp.
    if (params.editorBackdrop > 0.5) {
        vec3 viewport = vec3(229.0, 227.0, 216.0) / 255.0;
        vec3 paper = vec3(240.0, 238.0, 225.0) / 255.0;
        backdrop = srgbToLinear(mix(viewport, paper, (1.0 - v2fTexCoord.y) * 0.25));
        vec3 glow = max(bloom * params.exposure, vec3(0.0));
        // Retain bloom spilling past object silhouettes without exposing the backdrop.
        vec3 mappedGlow = displayToneMap(glow);
        backdrop += (vec3(1.0) - backdrop) * mappedGlow;
        if (coverage < 0.0001) {
            oColor = vec4(params.srgbOutput < 0.5 ? linearToSrgb(backdrop) : backdrop, 1.0);
            return;
        }
    }
    // MSAA resolves premultiplied radiance and coverage against the transparent
    // editor clear. Tone-map the covered surface, then blend it with the paper
    // in linear space; otherwise partially covered edges acquire black halos.
    vec3 sceneColor = sceneSample.rgb / max(coverage, 0.0001);
    vec4 ssrData    = texture(uSsrColor, uv);

    // ==========================================
    // 1. 采样并应用 SSAO
    // ==========================================
    float ssao = texture(uSsaoMap, uv).r;
    
    // 将环境光遮蔽直接乘到场景底色上（正片叠底，压暗角落）
    if (params.acesOptions.z < 0.5) sceneColor *= ssao;

    // ==========================================
    // 2. 叠加 SSR 倒影（修正变量名与混合逻辑）
    // ==========================================
    // 使用线性插值 (mix)：在有反射的地方显示反射，无反射的地方保留被 SSAO 压暗的底色
    if (params.acesOptions.z < 0.5) sceneColor = mix(sceneColor, ssrData.rgb, ssrData.a);
    
    // ==========================================
    // 3. 叠加 Bloom 并进行色调映射
    // ==========================================
    vec3 flare = params.editorBackdrop > 0.5 ? vec3(0.0) : lensFlare(v2fTexCoord);
    vec3 hdrColor = (sceneColor + bloom + flare) * params.exposure;

    vec3 mapped = displayToneMap(hdrColor);
    if (params.editorBackdrop > 0.5) mapped = mix(backdrop, mapped, coverage);
    // The sRGB final target handles encoding; UNORM needs explicit encoding.
    if (params.srgbOutput < 0.5) mapped = linearToSrgb(mapped);

    oColor = vec4(mapped, 1.0);
}
