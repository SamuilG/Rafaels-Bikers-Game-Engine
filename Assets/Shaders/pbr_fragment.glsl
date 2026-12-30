#include "pbr_common.glsl"
#include "tonemap.glsl"
#include "environment.glsl"
#include "checkpoint_wave.glsl"

// ==========================================
// 1. 结构体定义 (必须与 C++ 严格对齐)
// ==========================================
layout(push_constant) uniform PushConstants {
    mat4 transform;        // Offset 0
    vec4 baseColorFactor;  // Offset 64
    vec4 emissiveFactor;   // Offset 80
    float metallicFactor;  // Offset 96
    float roughnessFactor; // Offset 100
    float alphaCutoff;     // Offset 104
    uint drawFlags;        // Offset 108 (high bit)
    vec4 clipPlane;        // Offset 112
} pc;
#ifdef PBR_GBUFFER
layout(location = 0) out vec4 oGAlbedo;
layout(location = 1) out vec4 oGNormal;
layout(location = 2) out vec4 oGEmissive;
layout(location = 3) out vec4 oGMaterial;
#ifdef PBR_LAYER_VISIBILITY
layout(location = 4) out uvec4 oLayerGloss;
vec3 localLayerResponse;
#endif
#else
layout( location = 0 ) out vec4 oColor;       // 正常场景颜色
layout(location = 1) out vec4 oSceneMask; // R: Bloom coverage, A: portal grade marker.
#ifdef PBR_TRANSPARENT
layout(location = 2) out float oReactive;
#else
layout( location = 2 ) out vec4 oNormal;
#endif

#endif
layout( location = 0 ) in vec2 v2fTexCoord;
layout( location = 1 ) in vec3 v2fNormal;
layout( location = 2 ) in vec3 v2fPos;

layout(location = 3) in vec4 v2fCheckpoint; // frozen local position and interpolated shear
layout(location = 4) flat in float v2fCoverage;

layout( set = 1, binding = 0 ) uniform sampler2D uTexColor;
layout( set = 1, binding = 1 ) uniform sampler2D uTexRoughness;
layout( set = 1, binding = 2 ) uniform sampler2D uTexMetalness;
layout( set = 1, binding = 3 ) uniform sampler2D uTexEmissive;
layout( set = 1, binding = 4 ) uniform sampler2D uTexNormal;
layout( set = 1, binding = 5 ) uniform sampler2D uTexAO;
layout(set = 1, binding = 6) uniform sampler2D uTexSpecular;
layout(set = 1, binding = 7) uniform sampler2D uTexSpecularColor;
layout(set = 1, binding = 8) uniform sampler2D uCoat;
layout(set = 1, binding = 9) uniform sampler2D uCoatRoughness;
layout(set = 1, binding = 10) uniform sampler2D uCoatNormal;
layout(set = 1, binding = 11) uniform sampler2D uSheen;
layout(set = 1, binding = 12) uniform sampler2D uSheenRoughness;
layout(set = 1, binding = 13) uniform sampler2D uAnisotropy;
layout(set = 1, binding = 14) uniform sampler2D uDiffuseTransmission;
layout(set = 1, binding = 15) uniform sampler2D uDiffuseTransmissionColor;
layout(set = 1, binding = 16) uniform sampler2D uHeight;
layout(set = 1, binding = 17) uniform sampler2D uTransmission;
layout(set = 1, binding = 18) uniform sampler2D uThickness;
layout(set = 1, binding = 19) uniform sampler2D uIridescence;
layout(set = 1, binding = 20) uniform sampler2D uFilmThickness;
#ifdef PBR_TRANSPARENT
layout(set = 3, binding = 0) uniform sampler2D uRefractionBackground;
#endif
layout(std140, set = 1, binding = 21) uniform MaterialUniform {
    vec4 strengths; // Normal XY scale, occlusion strength, emissive strength, IOR.
    vec4 specular;  // Linear RGB color, dielectric weight.
    vec4 coat;  // Weight, roughness, normal scale, normal texture present.
    vec4 sheen;
    vec4 fibers; // Anisotropy, radians, direction map present, layered shading.
    vec4 diffuseTransmission;
    vec4 parallax; // Depth in UV units, steps, source, reserved.
    vec4 volume; // Transmission, thickness, absorption distance, fade-out distance.
    vec4 absorption; // Linear transmittance per absorption distance, SSS radius.
    vec4 subsurface;
    vec4 film; // Weight, IOR, min and max nanometers.
} uMaterial;

#include "pbr_scene.glsl"
layout(constant_id = 0) const bool kLdrOutput = false;

const float PI = 3.14159265359;

vec3 LIGHT_POS = uScene.lightPos.xyz;
vec3 LIGHT_COLOR = uScene.lightColor.rgb;


#define PBR_SURFACE
#include "pbr_layers.glsl"
#include "pbr_lighting.glsl"

// Ordered 4x4 dither for partially covered fragments.
float ditherThreshold4x4(vec2 fragCoord)
{
    ivec2 cell = ivec2(mod(floor(fragCoord), 4.0));
    int index = cell.x + cell.y * 4;
    const float bayer[16] = float[](
         0.0,  8.0,  2.0, 10.0,
        12.0,  4.0, 14.0,  6.0,
         3.0, 11.0,  1.0,  9.0,
        15.0,  7.0, 13.0,  5.0
    );
    return (bayer[index] + 0.5) / 16.0;
}

float cameraOcclusionNoise(vec2 position)
{
    vec2 cell = floor(position);
    vec2 weight = smoothstep(vec2(0.0), vec2(1.0), fract(position));
    float seed = dot(cell, vec2(1.0, 57.0));
    vec4 corners = fract((seed + vec4(0.0, 1.0, 57.0, 58.0)) * 0.1031);
    corners *= corners + 33.33;
    corners = fract(2.0 * corners * corners);
    return mix(mix(corners.x, corners.y, weight.x),
               mix(corners.z, corners.w, weight.x), weight.y);
}

float cameraOcclusionCoverage()
{
    // The per-draw fade scales the core and ring together as the hole opens.
    if (pc.emissiveFactor.a >= 1.0) return 1.0;
    float outerRadius = uScene.occlusionTargetAndRadius.w * (1.0 - pc.emissiveFactor.a);
    if (outerRadius <= 0.0) return 1.0;

    vec3 toTarget = uScene.occlusionTargetAndRadius.xyz - uScene.cameraPos.xyz;
    float targetDistanceSquared = dot(toTarget, toTarget);
    if (targetDistanceSquared < 1e-6) return 1.0;

    vec3 toFragment = v2fPos - uScene.cameraPos.xyz;
    float depthFraction = dot(toFragment, toTarget) / targetDistanceSquared;
    if (depthFraction <= 0.0 || depthFraction >= 1.0) return 1.0;

    // Compare at fragment depth, where the cutout radius scales with distance
    // from the camera. This keeps the projected hole aligned with the rider.
    vec3 offset = toFragment - depthFraction * toTarget;
    float fragmentRadius = outerRadius * depthFraction;
    float distanceSquared = dot(offset, offset);
    if (distanceSquared >= fragmentRadius * fragmentRadius) return 1.0;

    const float clearCore = 2.5 / 8.0;
    const float ringStart = 3.75 / 8.0;
    const float outerFadeStart = 6.0 / 8.0;
    float distanceFromCenter = sqrt(distanceSquared) / fragmentRadius;
    if (distanceFromCenter <= clearCore) return 0.0;
    float coverage = 0.50 * smoothstep(clearCore, ringStart, distanceFromCenter) +
                     0.25 * smoothstep(ringStart, outerFadeStart, distanceFromCenter) +
                     0.25 * smoothstep(outerFadeStart, 1.0, distanceFromCenter);

    // Sample in rider-relative projected coordinates so the noise follows the
    // cutout and lines up across overlapping occluders on the same view ray.
    vec2 noisePosition = (mat3(uScene.camera) * offset).xy / fragmentRadius;
    float noise = mix(cameraOcclusionNoise(noisePosition * 7.0),
                      cameraOcclusionNoise(noisePosition * 17.0 + vec2(5.2, 9.1)), 0.30);
    // Reduce the distortion to zero at fully transparent and opaque coverage.
    return coverage + (2.0 * noise - 1.0) * 0.85 * coverage * (1.0 - coverage);
}

float checkpointSurfaceCoverage(vec4 frozen, inout vec3 emissive)
{
    bool placing = uScene.checkpointShape.z < 1.0;
    if (!placing && frozen.w <= checkpointTearThreshold) return 1.0;
    // Split each skewed cell into six tetrahedra by sorting its fractional
    // coordinates. Each chip keeps the same threshold as the surface stretches.
    vec3 p = frozen.xyz * 20.0;
    p += dot(p, vec3(1.0 / 3.0));
    vec3 f = fract(p);
    vec3 order = step(f.yzx, f.xyz);
    vec3 cell = 3.0 * floor(p) + order - order.zxy;
    vec3 h = fract(cell * vec3(0.1031, 0.1030, 0.0973));
    h += dot(h, h.yzx + 33.33);
    float chip = fract((h.x + h.y) * h.z);
    float threshold = checkpointTearThreshold + 2.15 * chip;
    float coverage = 1.0 - smoothstep(threshold, threshold + 0.16, frozen.w);
    if (placing) {
        // Reveal patches of the disturbed image under the returning flakes.
        // A moving silver glint fades with the waves, exposing the original material.
        float t = uScene.checkpointTiming.x;
        float radius = max(0.1, uScene.checkpointTiming.y);
        float arrival = checkpointArrival(checkpointAssemblyOrder(frozen.xyz, radius));
        float clarity = smoothstep(arrival - 0.27, arrival + 0.26, t);
        vec3 phase = checkpointRipplePhase(frozen.xyz / radius, t);
        float light = 0.68 * cos(phase.x) + 0.32 * sin(phase.y);
        float crest = smoothstep(0.38, 0.96, light);
        emissive += vec3(0.61, 0.85, 0.99) * checkpointChop(t) *
                    (0.12 + 0.56 * crest + 0.26 * (1.0 - clarity));
        coverage *= smoothstep(chip * 0.62, chip * 0.62 + 0.38, clarity);
    }
    return coverage;
}

// Two tapered segments: sky to the captured rider, then the remaining
// filament travelling through the scattering silhouette to the contact.
void drawCheckpointFilament()
{
    vec2 p = v2fTexCoord;
    float t = uScene.checkpointTiming.x;
    bool lower = v2fCheckpoint.x > 0.5;
    vec2 strike = v2fCheckpoint.yz;
    float travel = lower ? (t - strike.x) / (strike.y - strike.x) : t / strike.x;
    float tail = travel - p.y;
    float energy = smoothstep(-0.022, 0.010, tail) *
        (1.0 - smoothstep(0.0, lower ? 0.19 : 0.72, tail));
    // Let the outlines carry most of the light through the middle of the pose.
    if (lower) energy *= 0.16 + 0.84 * smoothstep(0.48, 0.94, travel);
    float x = abs(p.x);
    float pixel = min(0.65, fwidth(p.x));
    float line = 1.0 - smoothstep(0.025, 0.082 + pixel * 0.64, x);
    float glow = exp(-4.4 * x);
    float sinceHit = t - (lower ? strike.y : strike.x);
    float impact = exp(-7.0 * length(vec2(p.x, (1.0 - p.y) * 18.0)))
        * smoothstep(-0.012, 0.0, sinceHit) * (1.0 - smoothstep(0.0, 0.14, sinceHit));
    float light = (line + 0.36 * glow) * energy + impact;
    if (light < 0.045) discard;
    vec3 color = vec3(1.0, 1.025, 1.065) * (0.56 + 6.5 * light);
#ifdef PBR_GBUFFER
    oGAlbedo = vec4(0, 0, 0, 1);
    oGNormal = vec4(v2fNormal, 1.0);
    oGEmissive = vec4(color, 0.0);
    oGMaterial = vec4(1, 0, 0, 0);
#else
    oColor = vec4(kLdrOutput ? linearToSrgb(toneMapAces(color)) : color, 1.0);
    oSceneMask = vec4(1, 0, 0, 1);
#ifdef PBR_TRANSPARENT
    oReactive = 1.0;
#else
    oNormal = vec4(v2fNormal, 1.0);
#endif
#endif
}

vec3 getNormalFromMap(vec2 uv, out float normalMapVariance, out float footprintSquared)
{
    vec3 tangentNormal = texture(uTexNormal, uv).xyz * 2.0 - 1.0;
    float normalScale = uMaterial.strengths.x;
    // Averaging unit normals shortens the filtered vector. Keep that signal
    // before applying normal strength and renormalizing the shading direction.
    float meanLength = length(tangentNormal);
    float lengthDeficit = max(1.0 - meanLength - 0.002, 0.0);
    normalMapVariance = normalScale * normalScale * lengthDeficit / max(meanLength, 0.25);
    tangentNormal.xy *= normalScale;

    vec3 q1  = dFdx(v2fPos);
    vec3 q2  = dFdy(v2fPos);
    vec2 st1 = dFdx(v2fTexCoord);
    vec2 st2 = dFdy(v2fTexCoord);
    vec2 textureExtent = vec2(textureSize(uTexNormal, 0));
    vec2 texelDx = st1 * textureExtent;
    vec2 texelDy = st2 * textureExtent;
    footprintSquared = max(dot(texelDx, texelDx), dot(texelDy, texelDy));

    vec3 N   = normalize(v2fNormal);
    if ((pc.drawFlags & checkpointWaveDrawBit) != 0u) {
        vec3 face = cross(q1, q2);
        if (dot(face, face) > 1e-12) {
            face = normalize(face);
            float faceWeight = 0.68 * smoothstep(0.0, 1.15, v2fCheckpoint.w);
            N = normalize(mix(N, dot(N, face) < 0.0 ? -face : face, faceWeight));
        }
    }
    if (normalScale == 0.0) return N;
    vec3 tangent = q1 * st2.t - q2 * st1.t;
    if (dot(tangent,tangent) < 1e-24 || dot(tangentNormal,tangentNormal) < 1e-12) return N;
    vec3 T = normalize(tangent);
    if (abs(dot(N,T)) > 0.999999) return N;
    vec3 B = -normalize(cross(N, T));
    mat3 TBN = mat3(T, B, N);

    return normalize(TBN * tangentNormal);
}

void main()
{
#ifdef PBR_LAYER_VISIBILITY
    oLayerGloss = uvec4(0u);
#endif
    if ((pc.drawFlags & checkpointMarkerDrawBit) != 0u) {
        drawCheckpointFilament();
        return;
    }
    // --- 1. 材质属性采样 ---
    vec2 uv = v2fTexCoord;
    mat3 frame;
    vec3 V;
    if (uMaterial.parallax.x > 0.0 || uMaterial.fibers.w > 0.5) {
        frame = surfaceFrame(normalize(v2fNormal));
        V = normalize(uScene.cameraPos.xyz - v2fPos);
        if (uMaterial.parallax.x > 0.0) uv = parallaxUv(frame, V);
    }
    vec4 texColor = texture(uTexColor, uv);
    vec3 baseColor = (texColor * pc.baseColorFactor).rgb;

    float finalAlpha = texColor.a * pc.baseColorFactor.a;

    vec3 emissive = texture(uTexEmissive, uv).rgb * pc.emissiveFactor.rgb;
    emissive *= uMaterial.strengths.z;
    if ((pc.drawFlags & checkpointParticleDrawBit) != 0u && uScene.checkpointShape.z < 1.0) {
        vec3 b = v2fCheckpoint.xyz;
        vec3 pixels = b / max(fwidth(b), vec3(0.0001));
        float rim = 1.0 - smoothstep(0.025, 0.58, min(pixels.x, min(pixels.y, pixels.z)));
        emissive += vec3(0.93, 0.97, 1.0) * (0.075 + rim) * v2fCheckpoint.w;
    }

    // --- ORM 贴图解析 ---
    vec4 pbrSample = texture(uTexRoughness, uv);
    vec4 aoSample  = texture(uTexAO, uv);

    float roughness = clamp(pbrSample.g * pc.roughnessFactor, 0.02, 1.0);
    float metalness = clamp(pbrSample.b * pc.metallicFactor, 0.0, 1.0);
    float ao        = mix(1.0, aoSample.r, uMaterial.strengths.y);

    // glTF specular weight comes from alpha. The color view converts sRGB
    // to linear before multiplication. White fallback textures are neutral.
    float ior = uMaterial.strengths.w;
    float ratio = (ior - 1.0) / (ior + 1.0);
    float f0 = ior == 1.5 ? PBR_DEFAULT_F0 : ratio * ratio;
    vec3 tint = uMaterial.specular.rgb * texture(uTexSpecularColor, uv).rgb;
    float weight = uMaterial.specular.a * texture(uTexSpecular, uv).a;
    vec4 dielectric = vec4(clamp(tint * f0, 0.0, 1.0), clamp(weight, 0.0, 1.0));


    // --- 2. 几何向量计算 ---
    float normalMapVariance;
    float footprintSquared;
    vec3 N = getNormalFromMap(uv, normalMapVariance, footprintSquared);
    if (uMaterial.fibers.w > 0.5) sampleLayers(uv, frame, N, V);
    vec3 dNdX = dFdx(N);
    vec3 dNdY = dFdy(N);
    float screenNormalVariance = dot(dNdX, dNdX) + dot(dNdY, dNdY);
    // Broaden the GGX distribution in squared-alpha space. Convert back to
    // perceptual roughness for the shared direct lighting, IBL and G-buffer.
    float alpha = roughness * roughness;
    float alphaSquared = alpha * alpha;
    // Keep enough peak radiance on polished metal to seed reflections and Bloom.
    float varianceLimit = clamp(3.0 * alphaSquared, 0.016, 0.045);
    float variance = min(normalMapVariance + 0.125 * screenNormalVariance, varianceLimit);
    float filteredRoughness = sqrt(sqrt(min(alphaSquared + variance, 1.0)));
    // Less than half a texel per pixel resolves normal-map slopes. Keep the
    // derivative floor and fade in footprint filtering up to one texel per pixel.
    float resolvedRoughness = clamp(max(roughness, 0.05 * screenNormalVariance), 0.02, 1.0);
    roughness = mix(resolvedRoughness, filteredRoughness, smoothstep(0.25, 1.0, footprintSquared));


    // --- 3. 阴影计算 ---
    // Derivatives are evaluated uniformly before alpha/dither/clip discard.
    // Forward and G-buffer must use the same helper invocations at cut edges.
    if (dot(uScene.portalClipPlane.xyz, uScene.portalClipPlane.xyz) > 0.0001 &&
        dot(vec4(v2fPos, 1.0), uScene.portalClipPlane) < 0.0) {
        discard;
    }
    if (dot(pc.clipPlane.xyz, pc.clipPlane.xyz) > 0.0001 &&
        dot(vec4(v2fPos, 1.0), pc.clipPlane) < 0.0) {
        discard;
    }

    if (finalAlpha < pc.alphaCutoff) {
        discard;
    }
#ifdef PBR_TRANSPARENT
    if (finalAlpha <= 0.00001) discard;
#endif

    float coverage = cameraOcclusionCoverage() * clamp(v2fCoverage, 0.0, 1.0);
    if ((pc.drawFlags & checkpointWaveDrawBit) != 0u)
        coverage *= checkpointSurfaceCoverage(v2fCheckpoint, emissive);
    if (uMaterial.volume.w > 0.0) {
        float range = distance(uScene.cameraPos.xyz, v2fPos) / uMaterial.volume.w;
        // Dim luminous details before dithering their silhouettes to avoid bright speckles.
        emissive *= 1.0 - smoothstep(0.4, 0.8, range);
        coverage *= 1.0 - smoothstep(0.8, 1.0, range);
    }
    if (coverage <= 0.0) {
        discard;
    }

    if (coverage < 0.9999 && coverage <= ditherThreshold4x4(gl_FragCoord.xy)) {
        discard;
    }

#ifdef PBR_GBUFFER
    // The independent direct pass owns this emitter. Keep its visible glow
    // but omit it from the source sampled by all three screen-space solvers.
    bool indexedEmitter = (pc.drawFlags & 0x10000000u) != 0u;
    if (uMaterial.fibers.w > 0.5) {
        // Tangent frames, independent coat normals and all layer maps are
        // available here. Only the optional local visibility pass defers selected highlights.
        vec3 hdr = evaluatePbr(baseColor, metalness, roughness, ao, emissive, N, dielectric);
        oGAlbedo = vec4(layeredResponse, finalAlpha);
        // Layered SSR already reads its reflection roughness from GMaterial.r.
        // Keep AO separate so sky takeover does not attenuate local bounces.
        oGNormal = vec4(normalize(N), uScene.deferredSky > 0.0 ? ao : roughness);
        vec3 scatter = layers.scattering * (1.0 - metalness);
        if (pbrMax(scatter) > 0.0) {
            float radiusUV = clamp(0.5 * abs(uScene.projection[1][1]) * gl_FragCoord.w *
                uMaterial.absorption.a, 0.00006104, 0.25);
            oGMaterial = vec4(-radiusUV, clamp(layeredDiffuse, 0.0, 65504.0));
            oGEmissive = vec4(hdr, pbrPackRgb4(sqrt(scatter)));
        } else {
            float reflectionRoughness = mix(roughness, layers.coatRoughness, layers.coat);
            oGMaterial = vec4(-1.0 - reflectionRoughness, clamp(layeredDiffuse + (indexedEmitter ? vec3(0.0) : emissive), 0.0, 65504.0));
            oGEmissive = vec4(hdr, pbrPackRgb4(sqrt(max(layeredReflection,vec3(0.0)))));
        }
        return;
    }
    oGAlbedo = vec4(baseColor, finalAlpha);
    oGNormal = vec4(normalize(N), roughness);
    // Emission is nonnegative. Use the sign of the existing FP16 RGB, keeping
    // the metallic channel and the precision of very dim sources intact.
    vec3 glow = clamp(emissive, vec3(0.0), vec3(65504.0));
    oGEmissive = vec4(indexedEmitter ? -glow : glow, metalness);
    oGMaterial = vec4(ao, pbrPackDielectric(dielectric));
#else
    vec3 finalColor = evaluatePbr(baseColor, metalness, roughness, ao, emissive, N, dielectric);
#ifdef PBR_TRANSPARENT
    oColor = vec4(finalColor * finalAlpha, finalAlpha);
    oSceneMask = vec4(finalAlpha, 0.0, 0.0, finalAlpha);
    oReactive = 1.0;
#else
    oSceneMask = vec4(1.0, 0.0, 0.0, 1.0);
    vec3 outputColor = kLdrOutput ? linearToSrgb(toneMapAces(finalColor)) : finalColor;
    oColor = vec4(outputColor * finalAlpha, finalAlpha);
    oNormal = vec4(normalize(N), roughness);
#endif
#endif
}
