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
#ifdef DEFERRED_SSR
    float maxRoughness;
    float mirrorRoughness;
#endif
} pc;

#include "reflection_view.glsl"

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
    // Choose a tile at least as wide as the interval between extreme taps.
    // This covers the whole rectangle with at most two tiles on each axis,
    // even when a short ray crosses a coarse mip boundary.
    ivec2 spanMinusOne = max(lastPixel - firstPixel - 1, ivec2(0));
    int shift = max(2, findMSB(spanMinusOne.x | spanMinusOne.y) + 1);
    int mip = shift - 2; // Level zero covers 4x4 native pixels.
    if (mip >= levels) return false;

    ivec2 lo = firstPixel >> shift;
    ivec2 hi = lastPixel >> shift;
    vec2 a = texelFetch(uDepthHierarchy, lo, mip).rg;
    vec2 b = texelFetch(uDepthHierarchy, ivec2(hi.x, lo.y), mip).rg;
    vec2 c = texelFetch(uDepthHierarchy, ivec2(lo.x, hi.y), mip).rg;
    vec2 d = texelFetch(uDepthHierarchy, hi, mip).rg;
    vec2 bounds = vec2(min(min(a.x, b.x), min(c.x, d.x)), max(max(a.y, b.y), max(c.y, d.y)));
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

    const int groupSize = 4;
    int hitStep = 0;
    for (int first = 1; first <= maxSteps; first += groupSize) {
        int last = first + groupSize - 1;
        if (levels > 1 && last <= maxSteps) {
            vec4 firstClip = clipStart + clipStep * float(first);
            if (firstClip.w <= 0.0 || rayStart.z + rayStep.z * float(first) > 0.0) return vec2(-1.0);
            vec2 firstUV = (firstClip.xy / firstClip.w) * 0.5 + 0.5;
            if (!InsideViewport(firstUV)) return vec2(-1.0);

            vec4 lastClip = clipStart + clipStep * float(last);
            if (rayStart.z + rayStep.z * float(last) <= 0.0 &&
                CanSkipRaySamples(firstClip, firstUV, lastClip, clipThickness, depthSize, levels))
                continue;
        }

        // Issue independent depth reads together. The earliest hit or viewport
        // exit wins, in the same order as a scalar march. Clamp the final group
        // to the last legal step so that a partial group cannot extend the ray.
        uint hits = 0u, exits = 0u;
        for (int j = 0; j < groupSize; ++j) {
            float k = float(min(first + j, maxSteps));
            vec4 clip = clipStart + clipStep * k;
            float viewZ = rayStart.z + rayStep.z * k;
            vec2 uv = clip.w > 0.0 ? (clip.xy / clip.w) * 0.5 + 0.5 : vec2(-1.0);
            float depth = textureLod(uDepthMap, uv, 0.0).r;
            float delta = viewZ - reflectionViewZ(depth);
            hits |= uint(depth < 1.0 && delta < 0.0 && delta > -pc.thickness) << j;
            exits |= uint(viewZ > 0.0 || !InsideViewport(uv)) << j;
        }
        if ((hits | exits) != 0u) {
            int index = findLSB(hits | exits);
            if ((exits & (1u << index)) != 0u) return vec2(-1.0);
            hitStep = first + index;
            break;
        }
    }
    if (hitStep == 0) return vec2(-1.0);

    // Refine once after the march so neighboring rays can search together.
    vec3 p1 = rayStart + rayStep * float(hitStep - 1);
    vec3 p2 = rayStart + rayStep * float(hitStep);
    for (int j = 0; j < 5; ++j) {
        vec3 midPoint = mix(p1, p2, 0.5);
        vec4 midClip = uScene.projection * vec4(midPoint, 1.0);
        vec2 midUV = (midClip.xy / midClip.w) * 0.5 + 0.5;
        float midDepth = textureLod(uDepthMap, midUV, 0.0).r;
        if (midPoint.z < reflectionViewZ(midDepth))
            p2 = midPoint;
        else
            p1 = midPoint;
    }
    // A linear depth sample across a silhouette can invent a surface
    // between a foreground strip and a distant wall. Validate the refined
    // hit against the nearest texel's tangent plane. Comparing Z alone
    // would reject continuous slopes seen at a grazing angle.
    vec4 hitClip = uScene.projection * vec4(p2, 1.0);
    vec2 hitUV = (hitClip.xy / hitClip.w) * 0.5 + 0.5;
    ivec2 pixel = clamp(ivec2(hitUV * vec2(depthSize)), ivec2(0), depthSize - 1);
    float hitDepth = texelFetch(uDepthMap, pixel, 0).r;
    vec3 hitNormal = mat3(SSR_VIEW) * texelFetch(uNormalMap, pixel, 0).xyz;
    if (hitDepth >= 1.0 || dot(hitNormal, rayStep) >= 0.0) return vec2(-1.0);
    vec3 surface = reflectionViewPosition((vec2(pixel) + 0.5) / vec2(depthSize), hitDepth);
    if (abs(dot(hitNormal, p2 - surface)) > pc.thickness) return vec2(-1.0);
    return hitUV;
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
#ifdef DEFERRED_SSR
    // A planar SSR hit cannot represent a broad GGX lobe. Hand it off
    // gradually, then skip the screen traversal completely.
    float screenShare = 1.0 - smoothstep(pc.mirrorRoughness, pc.mirrorRoughness + 0.08, roughness);
    if (roughness > pc.maxRoughness || screenShare <= 0.0 || length(normalWorld) < 0.1) {
        oSsrColor = vec4(0.0); return;
    }
#else
    if (roughness > 0.45 || length(normalWorld) < 0.1) { oSsrColor = vec4(0.0); return; }
#endif

    vec3 viewPos = reflectionViewPosition(uv, depth);

    // =========================================================
    // 【保留优化】：硬性距离剔除，挽救你的 FPS！
    // =========================================================
    float pixelDist = length(viewPos);
    float safeMaxDist = max(abs(pc.maxDistance), 50.0);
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
        // The hybrid variant defers the GGX and roughness weights. An
        // intentionally weak glossy response is not a screen-space miss.
        if (pc.maxDistance < 0.0) {
            oSsrColor = vec4(refColor, edgeFactor * distFade * screenShare);
            return;
        }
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
