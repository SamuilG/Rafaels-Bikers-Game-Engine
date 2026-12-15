#ifdef DEFERRED_SSR
#include "pbr_common.glsl"
#include "environment.glsl"
#include "pbr_scene.glsl"
#include "pbr_specular_ibl.glsl"

#define SSR_INPUT_SET 2
#define SSR_VIEW uScene.camera
layout(set = 1, binding = 0) uniform sampler2D gAlbedo;
layout(set = 1, binding = 2) uniform sampler2D gEmissiveMetallic;
layout(set = 1, binding = 3) uniform sampler2D gMaterial;
#else
#define SSR_INPUT_SET 0
#define SSR_VIEW uScene.view
#endif

layout(location = 0) out vec4 oSsrColor;

layout(set = SSR_INPUT_SET, binding = 0) uniform sampler2D uSceneColor;
layout(set = SSR_INPUT_SET, binding = 1) uniform sampler2D uDepthMap;
layout(set = SSR_INPUT_SET, binding = 2) uniform sampler2D uNormalMap;
layout(set = SSR_INPUT_SET, binding = 4) uniform sampler2D uDepthHierarchy;

#ifndef DEFERRED_SSR
layout(scalar, set = 0, binding = 3) uniform UScene {
    mat4 view;
    mat4 projection;
    mat4 projCam;
    vec4 cameraPos;
} uScene;
#endif

layout(push_constant) uniform PushConstants {
    float stepSize;
    float maxSteps;
    float thickness;
    float maxDistance;
} pc;

vec3 GetViewPos(vec2 uv, float depth) {
    vec4 ndc = vec4(uv * 2.0 - 1.0, depth, 1.0);
    vec4 viewPos = inverse(uScene.projection) * ndc;
    return viewPos.xyz / viewPos.w;
}

float GetViewZ(float depth) {
    // Projection jitter only shifts clip X/Y. Solve clipZ / clipW = depth for view Z.
    vec2 z = uScene.projection[2].zw;
    vec2 w = uScene.projection[3].zw;
    return (w.x - depth * w.y) / (depth * z.y - z.x);
}

bool InsideViewport(vec2 uv) {
    return all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0)));
}

bool CanSkipRaySamples(vec4 firstClip, vec2 firstUV, vec4 lastClip, vec2 clipThickness,
    ivec2 depthSize, int levels) {
    if (lastClip.w <= 0.0) return false;
    vec2 lastUV = (lastClip.xy / lastClip.w) * 0.5 + 0.5;
    if (!InsideViewport(lastUV)) return false;

    // Perspective-divided coordinates remain monotonic for positive clip W.
    // Include both bilinear neighbors at either end of the projected segment.
    ivec2 firstPixel = max(ivec2(floor(min(firstUV, lastUV) * vec2(depthSize) - 0.501)), ivec2(0));
    ivec2 lastPixel = min(ivec2(floor(max(firstUV, lastUV) * vec2(depthSize) + 0.501)), depthSize - 1);
    ivec2 differentBits = firstPixel ^ lastPixel;
    int shift = max(2, findMSB(differentBits.x | differentBits.y) + 1);
    int mip = shift - 2;
    if (mip >= levels) return false;

    vec2 bounds = texelFetch(uDepthHierarchy, firstPixel >> shift, mip).rg;
    if (bounds.x >= 1.0) return true;
    const float depthGuard = 0.00000024;
    float minDepth = bounds.x - depthGuard;
    if (max(firstClip.z - minDepth * firstClip.w, lastClip.z - minDepth * lastClip.w) < 0.0) return true;

    // A valid hit is behind a surface by less than the view-space thickness.
    vec2 nearFirst = firstClip.zw + clipThickness;
    vec2 nearLast = lastClip.zw + clipThickness;
    float maxDepth = bounds.y + depthGuard;
    return min(nearFirst.y, nearLast.y) > 0.0 &&
        min(nearFirst.x - maxDepth * nearFirst.y, nearLast.x - maxDepth * nearLast.y) > 0.0;
}

vec2 TraceRay(vec3 rayStart, vec3 rayStep, int maxSteps) {
    const vec4 clipStart = uScene.projection * vec4(rayStart, 1.0);
    const vec4 clipStep = uScene.projection * vec4(rayStep, 0.0);
    const vec2 projectionZ = uScene.projection[2].zw;
    const vec2 clipThickness = projectionZ * pc.thickness;
    const ivec2 depthSize = textureSize(uDepthMap, 0);
    const int levels = textureQueryLevels(uDepthHierarchy);

    int first = 1;
    if (levels > 1 && maxSteps >= 8) {
        vec4 firstClip = clipStart + clipStep;
        float firstZ = rayStart.z + rayStep.z;
        if (firstClip.w <= 0.0 || firstZ > 0.0) return vec2(-1.0);
        vec2 firstUV = (firstClip.xy / firstClip.w) * 0.5 + 0.5;
        if (!InsideViewport(firstUV)) return vec2(-1.0);

        const float end = float(min(16, maxSteps));
        vec4 lastClip = clipStart + clipStep * end;
        if (rayStart.z + rayStep.z * end <= 0.0 &&
                CanSkipRaySamples(firstClip, firstUV, lastClip, clipThickness, depthSize, levels))
            first = int(end) + 1;
    }

    for (int step = first; step <= maxSteps; ++step) {
        vec4 clip = clipStart + clipStep * float(step);
        float viewZ = rayStart.z + rayStep.z * float(step);
        if (clip.w <= 0.0 || viewZ > 0.0) break;
        vec2 uv = (clip.xy / clip.w) * 0.5 + 0.5;
        if (!InsideViewport(uv)) break;

        float sampleDepth = textureLod(uDepthMap, uv, 0.0).r;
        if (sampleDepth >= 1.0) continue;
        float depthDiff = viewZ - GetViewZ(sampleDepth);
        if (depthDiff >= 0.0 || depthDiff <= -pc.thickness) continue;
        vec3 p1 = rayStart + rayStep * float(step - 1);
        vec3 p2 = rayStart + rayStep * float(step);
        vec2 hitUV;
        for (int j = 0; j < 5; ++j) {
            vec3 midPoint = mix(p1, p2, 0.5);
            vec4 midClip = uScene.projection * vec4(midPoint, 1.0);
            hitUV = (midClip.xy / midClip.w) * 0.5 + 0.5;
            float midDepth = textureLod(uDepthMap, hitUV, 0.0).r;
            if (midPoint.z < GetViewZ(midDepth))
                p2 = midPoint;
            else
                p1 = midPoint;
        }
        return hitUV;
    }
    return vec2(-1.0);
}

void main() {
    vec2 uv = gl_FragCoord.xy / vec2(textureSize(uSceneColor, 0));
    float depth = texture(uDepthMap, uv).r;

    // 天空盒不需要反射
    if (depth >= 1.0) { oSsrColor = vec4(0.0); return; }

    vec4 normalData = texture(uNormalMap, uv);
    vec3 normalWorld = normalData.xyz;
    float roughness = normalData.a;
#ifdef DEFERRED_SSR
    vec4 material = texelFetch(gMaterial, ivec2(gl_FragCoord.xy), 0);
    // For a diffusing surface the secondary channel carries the scattering
    // profile. Keep its glossy environment term instead of replacing it.
    if (material.r < 0.0 && material.r > -1.0) { oSsrColor = vec4(0.0); return; }
    if (material.r <= -1.0) roughness = -material.r - 1.0;
#endif

    // 粗糙度拦截
    if (roughness > 0.45 || length(normalWorld) < 0.1) { oSsrColor = vec4(0.0); return; }

    vec3 viewPos = GetViewPos(uv, depth);

    // =========================================================
    // 【保留优化】：硬性距离剔除，挽救你的 FPS！
    // =========================================================
    float pixelDist = length(viewPos);
    float safeMaxDist = max(pc.maxDistance, 50.0);
    if (pixelDist > safeMaxDist) { oSsrColor = vec4(0.0); return; }

    vec3 normalView = normalize(mat3(SSR_VIEW) * normalWorld);
    vec3 viewDir = normalize(viewPos);
    vec3 reflectDir = normalize(reflect(viewDir, normalView));

    // 脑后透视拦截
    if (viewPos.z + reflectDir.z * 0.1 > 0.0) { oSsrColor = vec4(0.0); return; }

    // =========================================================
    // 2. 远距离步长缩放
    // =========================================================
    float distFactor = smoothstep(10.0, safeMaxDist, pixelDist);
    float dynamicStepSize = mix(pc.stepSize, pc.stepSize * 1.5, distFactor);
    int dynamicMaxSteps = int(mix(pc.maxSteps, pc.maxSteps * 0.6, distFactor));

    vec3 rayStart = viewPos + normalView * 0.05 + reflectDir * 0.05;
    vec2 hitUV = TraceRay(rayStart, reflectDir * dynamicStepSize, dynamicMaxSteps);

    if (hitUV.x >= 0.0) {
        // =========================================================
        // 1. 强力屏幕边缘淡出 (专治拉伸形变)
        // =========================================================
        vec2 screenNDC = hitUV * 2.0 - 1.0;
        float maxNDC = max(abs(screenNDC.x), abs(screenNDC.y));
        float edgeFactor = 1.0 - smoothstep(0.8, 1.0, maxNDC);

        // =========================================================
        // 2. 菲涅尔视角衰减
        // =========================================================
        float NdotV = max(dot(normalView, -viewDir), 0.0);

        // =========================================================
        // 3. 距离淡出
        // =========================================================
        float distFade = 1.0 - smoothstep(safeMaxDist * 0.8, safeMaxDist, pixelDist);

        vec3 refColor = texture(uSceneColor, hitUV).rgb;
        float roughnessFade = clamp(1.0 - roughness * 2.0, 0.0, 1.0);

        // 终极 Alpha 混合：把边缘裁剪和视角衰减全部乘进去
        float confidence = edgeFactor * distFade * roughnessFade;
#ifdef DEFERRED_SSR
        ivec2 pixel = ivec2(gl_FragCoord.xy);
        vec4 albedo = texelFetch(gAlbedo, pixel, 0);
        float metalness = texelFetch(gEmissiveMetallic, pixel, 0).a;
        vec3 response;
        if (material.r <= -1.0) {
            response = pbrUnpackRgb4(metalness);
            response *= response;
        } else {
            vec4 fresnel = pbrFresnelTerms(albedo.rgb, metalness, pbrUnpackDielectric(material.gba));
            vec2 dfg = textureLod(uBrdfLut, vec2(max(NdotV, 0.0001), roughness), 0.0).rg;
            response = pbrSpecularIblResponse(fresnel, dfg, pbrEnergyCompensation(fresnel.rgb, dfg));
        }
        vec3 replacement = refColor * response;
        if (uScene.iblEnabled == 1) {
            vec3 worldReflection = transpose(mat3(SSR_VIEW)) * reflectDir;
            // Match the specular IBL term already present in scene color.
            replacement -= pbrSampleSpecularEnvironment(worldReflection, roughness) *
                response * max(uScene.iblParams.z, 0.0) * max(uScene.iblParams.x, 0.0);
        }
        // RGB is a signed, premultiplied HDR correction. No hit leaves it zero.
        float materialAo = material.r < 0.0 ? 1.0 : material.r;
        vec3 correction = replacement * (confidence * materialAo * albedo.a);
        oSsrColor = vec4(clamp(correction, vec3(-65504.0), vec3(65504.0)), confidence);
#else
        float fresnelFade = mix(0.2, 1.0, pow(1.0 - NdotV, 3.0));
        oSsrColor = vec4(refColor, confidence * fresnelFade);
#endif
    } else {
        oSsrColor = vec4(0.0);
    }
}
