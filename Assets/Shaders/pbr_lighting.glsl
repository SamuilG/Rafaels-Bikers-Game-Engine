#ifndef STEER_PBR_LIGHTING_GLSL
#define STEER_PBR_LIGHTING_GLSL
#include "shadow_sampling.glsl"
#include "pbr_specular_ibl.glsl"
#ifdef PBR_LAYER_VISIBILITY
#include "packed_radiance.glsl"
#endif
#if defined(PBR_LAYER_VISIBILITY) || defined(PBR_LOCAL_VISIBILITY)
// Fade into the original shadow for negligible HDR highlights. In these
// pixels ReSTIR still traces its own diffuse visibility when required.
float visibilityWeight(vec3 radiance) {
    return smoothstep(0.0018, 0.004, max(radiance.r,max(radiance.g,radiance.b)));
}
#endif
#ifdef PBR_GI_SOURCE
vec3 giSource = vec3(0.0);
#endif
vec3 evaluatePbr(vec3 baseColor, float metalness, float roughness, float ao, vec3 emissive, vec3 N, vec4 dielectric) {
    vec3 V = normalize(uScene.cameraPos.xyz - v2fPos);
    float shadow = calculate_shadow();

    // --- 4. 多光源光照累加 ---
    vec3 totalLo = vec3(0.0);
    vec4 fresnel = pbrFresnelTerms(baseColor, metalness, dielectric);
    vec3 F0 = fresnel.rgb;
    float F90 = fresnel.a;
    float NoV = clamp(dot(N, V), 0.0001, 1.0);
    vec2 dfg = textureLod(uBrdfLut, vec2(NoV, roughness), 0.0).rg;
    vec3 energyCompensation = pbrEnergyCompensation(F0, dfg);

    for (uint i = 0; i < uScene.lightCount; ++i)
    {
        GpuLight light = uScene.lights[i];
        vec3 L_dir;
        float attenuation = 1.0;
        float spotShadow = 1.0;

        if (light.position.w == 0.0)
        {
            L_dir = light.position.xyz;
        }
        else if (light.position.w == 1.0)
        {
            L_dir = light.position.xyz - v2fPos;
            float dist = length(L_dir);
            attenuation = clamp(1.0 - dist / light.direction.w, 0.0, 1.0);
            attenuation *= attenuation;
        }
        else
        {
            L_dir = light.position.xyz - v2fPos;
            float dist = length(L_dir);
            float distAtten = clamp(1.0 - dist / light.direction.w, 0.0, 1.0);
            distAtten *= distAtten;

            vec3 L_spot = normalize(L_dir);
            vec3 SpotDir = normalize(light.direction.xyz);

            float theta = dot(L_spot, -SpotDir);
            float epsilon = light.params.x - light.params.y;
            float spotAtten = clamp((theta - light.params.y) / max(epsilon, 0.00001), 0.0, 1.0);

            vec4 lightSpacePos = uScene.lightVP[3] * vec4(v2fPos, 1.0);
            vec3 projCoords = lightSpacePos.xyz / lightSpacePos.w;
            projCoords.xy = projCoords.xy * 0.5 + 0.5;

            if (light.params.w == 2.0 && lightSpacePos.w > 0.0 &&
                projCoords.z >= 0.0 && projCoords.z <= 1.0 &&
                projCoords.x >= 0.0 && projCoords.x <= 1.0 &&
                projCoords.y >= 0.0 && projCoords.y <= 1.0)
            {
                float s_bias = 0.002;
                spotShadow = texture(uShadowMap, vec4(projCoords.xy, 3.0, projCoords.z - s_bias));
            }

            attenuation = distAtten * spotAtten;
        }

        vec3 L = normalize(L_dir);
        vec3 H = dot(L+V,L+V) > 1e-10 ? normalize(L + V) : N;

        float NdotL = max(dot(N, L), 0.0);
        float NdotV = max(dot(N, V), 0.0001);
        float NdotH = max(dot(N, H), 0.0);
        float VdotH = max(dot(V, H), 0.0);

        float currentShadow = (light.params.w == 1.0) ? shadow : 1.0;
#ifdef PBR_CONTACT_SHADOWS
        // Visibility from the same occluder is counted once. Keep dark CSM
        // regions, light strength, local lights and all ambient terms intact.
        if (i == 0u && light.params.w == 1.0 && light.position.w == 0.0)
            currentShadow = min(currentShadow, contactVisibility);
#endif
        if (i == 0u && light.position.w == 0.0 && uScene.atmosphere.sun.w > 0.0)
            currentShadow *= cloudSunVisibility(uScene.atmosphere, v2fPos);
#if defined(PBR_LAYER_VISIBILITY) || defined(PBR_LOCAL_VISIBILITY)
        vec3 incident = light.color.rgb * light.color.a * attenuation * currentShadow;
        vec3 Li = incident * spotShadow;
#else
        attenuation *= spotShadow;
        vec3 Li = light.color.rgb * light.color.a * attenuation * currentShadow;
#endif

        // --- 物理 BRDF ---

        vec3 F = F0 + (F90 - F0) * pow(1.0 - VdotH, 5.0);
        vec3 kS = F;

        vec3 kD = (vec3(1.0) - kS) * (1.0 - metalness);
        // Only the main Deferred receiver transfers its diffuse lobe to DI.
        // Keep GGX at pixel rate, including its per-light visibility.
        bool sampledDiffuse = false;
#if defined(PBR_DEFERRED_LIGHTING) || defined(PBR_GBUFFER)
        sampledDiffuse = (uScene.sampledDiffuseMask & (1u << i)) != 0u;
        if (sampledDiffuse) kD = vec3(0.0);
#endif

        float LdotH = max(dot(L, H), 0.0);
        float fd90 = 0.5 + 2.0 * roughness * LdotH * LdotH;
        float lightScatter = 1.0 + (fd90 - 1.0) * pow(1.0 - NdotL, 5.0);
        float viewScatter  = 1.0 + (fd90 - 1.0) * pow(1.0 - NdotV, 5.0);
        vec3 disneyDiffuse = (baseColor / PI) * lightScatter * viewScatter;

        float alphaBRDF = pbrAlpha(roughness);
#ifdef PBR_SURFACE
        if (uMaterial.fibers.w > 0.5) {
            totalLo += directLayers(N, V, L, H, Li, fresnel, energyCompensation,
                disneyDiffuse, metalness, alphaBRDF, light.params.z, sampledDiffuse);
#ifdef PBR_LAYER_VISIBILITY
            // Evaluate the full material only here. Send just the selected
            // unshadowed share forward, in the same slot order as the DI mask.
            vec3 gloss = localLayerResponse * incident;
            float share = 0.0;
            if ((uScene.localVisibilityMask & (1u << i)) != 0u) {
                float radius = uScene.localVisibilityDistance;
                float fade = 1.0 - smoothstep(0.85*radius,radius,length(uScene.cameraPos.xyz-v2fPos));
                share = fade * visibilityWeight(gloss);
                if (share > 0.0) {
                    int lane = bitCount(uScene.localVisibilityMask & ((1u << i)-1u));
                    oLayerGloss[lane] = packSignal(max(gloss * share,vec3(0.0)));
                }
            }
            totalLo += gloss * ((1.0 - share) * spotShadow);
#endif
            continue;
        }
#endif
        float D = D_GGX(alphaBRDF, NdotH);
        float visibility = V_SmithGGXCorrelated(alphaBRDF, NdotV, NdotL);
        vec3 Lspecular = D * visibility * F * energyCompensation;
        // =========================================================
        // 【核心修改】：应用从 C++ 传来的高光系数
        // =========================================================
        float specMultiplier = light.params.z;
        Lspecular *= specMultiplier; // 瞬间抹除或减弱特定光源的高光！

#ifdef PBR_LOCAL_VISIBILITY
        if ((pc.local.x & (1u << i)) != 0u && localFade > 0.0 && NdotL > 0.0) {
            float share = localFade * visibilityWeight(Lspecular * incident * NdotL);
            // Replace just the queried share of the shadow, never multiply two shadows.
            if (share > 0.0)
                Li = incident * mix(spotShadow, traceLocalLight(i, light.position.xyz), share);
        }
#endif
        totalLo += (kD * disneyDiffuse + Lspecular) * Li * NdotL;
#ifdef PBR_GI_SOURCE
        // A Lambertian source is independent of the main camera's view direction.
        if (!sampledDiffuse) giSource += (1.0 - F0) * (1.0 - metalness) * (baseColor / PI) * Li * NdotL;
#endif
    }
// =================================================================
    // 5. Split-sum environment lighting and final HDR radiance.
    // =================================================================
    vec3 Lambient = vec3(0.0);
#ifdef PBR_SURFACE
    if (uMaterial.fibers.w > 0.5) {
        Lambient = environmentLayers(N, V, baseColor, metalness, roughness, ao, fresnel, dfg, energyCompensation);
        return clamp(Lambient + totalLo + emissive, vec3(0.0), vec3(65504.0));
    }
#endif
    if (uScene.iblEnabled == 1) {
        // The cosine-convolved cubemap stores irradiance / pi.
        vec3 ambientIrradiance = textureLod(uDiffuseEnvironment, environmentDirection(N, uScene.iblParams.w), 0.0).rgb;
        ambientIrradiance = environmentColor(ambientIrradiance, uScene.environmentTint);
        vec3 kD_env = pbrDiffuseIblWeight(fresnel, metalness, roughness, NoV);
        vec3 LambientDiffuse = ambientIrradiance * baseColor * kD_env;
#ifdef PBR_DEFERRED_LIGHTING
        // The active GI composite supplies the complete blended diffuse sky term.
        // Leave specular IBL here for the split-sum response and SSR correction.
        if (uScene.deferredSky > 0.0) LambientDiffuse = vec3(0.0);
#endif
#ifdef PBR_GI_SOURCE
        // Only the remaining legacy sky can illuminate the source unoccluded.
        // Visibility at the receiver is evaluated later by SSGI.
        giSource += ambientIrradiance * baseColor * (1.0 - F0) * (1.0 - metalness) *
            max(uScene.iblParams.y, 0.0) * ao * max(uScene.iblParams.x, 0.0) * (1.0 - uScene.deferredSky);
#endif
        vec3 R = reflect(-V, N);
        vec3 prefiltered = pbrSampleSpecularEnvironment(R, roughness);
        vec3 LambientSpecular = prefiltered * pbrSpecularIblResponse(fresnel, dfg, energyCompensation);
        Lambient = (LambientDiffuse * max(uScene.iblParams.y, 0.0) +
            LambientSpecular * max(uScene.iblParams.z, 0.0)) * ao * max(uScene.iblParams.x, 0.0);
    }
    // 最终合并（如果 IBL 关闭，Lambient 就是 vec3(0.0)）
    // Bound stored HDR radiance to the finite RGBA16F range.
    return clamp(Lambient + totalLo + emissive, vec3(0.0), vec3(65504.0));
}
#endif
