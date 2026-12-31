#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_scalar_block_layout : require
#define SSGI_SET 1
#include "ssgi_common.glsl"
#include "pbr_common.glsl"
#include "pbr_scene.glsl"
#include "environment.glsl"
#include "deferred_screen_effects.glsl"

layout(set = SSGI_SET, binding = 7) uniform sampler2D geometryGuide;
layout(set = SSGI_SET, binding = 8) uniform sampler2D filteredIndirect;
layout(set = SSGI_SET, binding = 9) uniform sampler2D albedo;
layout(set = SSGI_SET, binding = 10) uniform sampler2D emissiveMetallic;
layout(set = SSGI_SET, binding = 11) uniform sampler2D sceneColor;
layout(set = SSGI_SET, binding = 13) uniform sampler2D ssao;
layout(set = SSGI_SET, binding = 14) uniform sampler2D gMaterial;
layout(location = 0) out vec4 color;

// Adjacent trace samples are two full pixels apart. A missing interior pixel
// is exactly halfway between two samples (or two diagonal pairs). Reciprocal
// view depth is affine on a perspective-projected plane, even at grazing angles.
bool planePair(ivec2 a, ivec2 b, vec4 center, out vec4 light) {
    vec4 left = texelFetch(geometryGuide, a, 0);
    vec4 right = texelFetch(geometryGuide, b, 0);
    vec2 limits = ssgi.viewAxes[2].xy;
    if (min(left.w, right.w) <= 0.0 ||
        min(dot(left.xyz, center.xyz), dot(right.xyz, center.xyz)) < limits.y ||
        dot(left.xyz, right.xyz) < limits.y) return false;

    vec2 ratio = center.w / vec2(left.w, right.w);
    // Also bound the slope so unrelated foreground/background surfaces
    // cannot compensate each other across an occluding edge.
    if (max(abs(ratio.x - 1.0), abs(ratio.y - 1.0)) > 0.33334 ||
        abs(0.5 * (ratio.x + ratio.y) - 1.0) > limits.x) return false;
    light = 0.5 * (texelFetch(filteredIndirect, a, 0) + texelFetch(filteredIndirect, b, 0));
    return true;
}

bool recoverPlane(ivec2 pixel, ivec2 origin, vec2 fraction, vec4 center, out vec4 light) {
    // The clamped first row/column has no sample on the other side.
    // ssgiHalfGrid maps the final odd-sized interval directly to its endpoints.
    if (pixel.x == 0 || pixel.y == 0) return false;
    ivec2 stepXY = ivec2(greaterThan(fraction, vec2(0.0)));
    if (all(equal(stepXY, ivec2(0)))) return false;
    bool first = planePair(origin, origin + stepXY, center, light);
    if (stepXY.x * stepXY.y == 0) return first;
    vec4 other;
    if (!planePair(origin + ivec2(1, 0), origin + ivec2(0, 1), center, other)) return first;
    light = first ? 0.5 * (light + other) : other;
    return true;
}

vec4 upsample(ivec2 pixel, vec4 center) {
    if (rtgiNative()) return texelFetch(filteredIndirect, pixel, 0);
    ivec2 size = textureSize(filteredIndirect, 0);
    vec2 grid = ssgiHalfGrid(vec2(pixel));
    ivec2 origin = ivec2(floor(grid));
    vec2 fraction = fract(grid);
    vec4 sum = vec4(0.0), backup = vec4(0.0);
    float total = 0.0, support = 0.0;
    vec2 slope = vec2(0.0);
    for (int y = 0; y <= 1; ++y) for (int x = 0; x <= 1; ++x) {
        ivec2 tap = clamp(origin + ivec2(x, y), ivec2(0), size - 1);
        vec2 bilinear = mix(1.0 - fraction, fraction, vec2(x, y));
        vec4 guide = texelFetch(geometryGuide, tap, 0);
        float match = guideWeight(center, guide);
        if (usesRtgi() && guide.w > 0.0) {
            // Give a close surface with a bevel or normal map a small vote
            // when none of the four samples matches the shading normal.
            float dz = abs(guide.w - center.w) / max(center.w, 0.25);
            if (x == 1 && y == 0) slope.x = dz;
            if (x == 0 && y == 1) slope.y = dz;
            match += 0.02 * (1.0 - smoothstep(0.015, 0.05, dz)) *
                smoothstep(-0.2, 0.6, dot(guide.xyz, center.xyz));
        }
        float weight = bilinear.x * bilinear.y * match;
        vec4 signal = texelFetch(filteredIndirect, tap, 0);
        if (usesRtgi()) {
            // Preserve valid bilinear samples. A thin surface aligned exactly
            // with a grid line may only have support on the opposite row.
            backup += signal * match;
            support += match;
        }
        sum += signal * weight;
        total += weight;
    }
    // Missing support on a thin occluded silhouette must not inject open sky.
    if (usesRtgi()) {
        if (total > 0.0001) {
            vec4 value = sum / total;
            // On slopes the denoiser can lose an entire axis of neighbors.
            // Stabilize the remaining isolated trace columns/rows with a
            // symmetric pair. Never extend a pair across a clamped boundary.
            slope *= 1.0 - 2.0 * fraction;
            float steepness = max(slope.x, slope.y);
            if (ssgi.viewAxes[2].x > 0.0 && steepness > 0.05) {
                ivec2 axis = slope.x > slope.y ? ivec2(1,0) : ivec2(0,1);
                ivec2 a = origin - axis;
                ivec2 b = origin + axis + ivec2(2.0 * fraction);
                vec4 pair;
                if (all(greaterThanEqual(a, ivec2(0))) && all(lessThan(b, size)) &&
                    all(equal(ssgiFullPixel(a) + ssgiFullPixel(b), 2 * pixel)) &&
                    planePair(a, b, center, pair))
                    value = mix(value, pair, 0.5 * smoothstep(0.05, 0.10, steepness));
            }
            return value;
        }
        if (support > 0.0001) return backup / support;
        vec4 recovered;
        if (ssgi.viewAxes[2].x > 0.0 && recoverPlane(pixel, origin, fraction, center, recovered))
            return recovered;
        return vec4(0, 0, 0, rtgiGuided() ? 0 : 1);
    }
    return sum / max(total, 0.05);
}

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    color = texelFetch(sceneColor, pixel, 0);
    bool indirectOnly = (ssgi.flags & 4u) != 0u;
    if (texelFetch(ssgiBright, pixel, 0).a > 1.5) {
        if (indirectOnly) color.rgb = vec3(0.0);
        return;
    }
    if (rcDebugView() != 0 || rtgiDebug() >= 4u) {
        color.rgb = texelFetch(filteredIndirect, rtgiNative() ? pixel : pixel / 2, 0).rgb;
        return;
    }
    vec3 bounced = vec3(0.0), sky = vec3(0.0);
    float visibility = 0.0;
    vec4 center = surfaceGuide(pixel);
    bool unified = ssgi.viewAxes[1].w > 0.5;
    if (ssgi.frame == 4u) {
        color.rgb = center.w > 0.0 ? giGainView(ssgi.strength,
            screenSky() ? uScene.iblParams.x * ssgi.viewAxes[0].w : 0.0, uScene.deferredSky) : vec3(0);
        return;
    }
    if (center.w > 0.0 && (ssgi.strength > 0.0 || screenSky())) {
        vec4 material = texelFetch(albedo, pixel, 0);
        float metal = texelFetch(emissiveMetallic, pixel, 0).a;
        vec4 surface = texelFetch(gMaterial, pixel, 0);
        vec3 diffuseResponse = material.rgb;
        vec3 skyResponse = material.rgb;
        float roughnessOrAo = texelFetch(ssgiNormal, pixel, 0).a;
        if (surface.r >= 0.0) {
            vec4 fresnel = pbrFresnelTerms(material.rgb, metal, pbrUnpackDielectric(surface.gba));
            diffuseResponse *= (1.0 - metal) * clamp(1.0 - fresnel.rgb, 0.0, 1.0);
            if (unified) {
                skyResponse = diffuseResponse * surface.r;
            } else if (screenSky()) {
                // Match the view-dependent diffuse lobe in deferred lighting.
                vec4 axis = ssgi.projection[3] - ssgi.projection[2] * center.w;
                vec2 xy = ((ssgiUv(pixel) * 2.0 - 1.0) * axis.w - axis.xy) /
                    vec2(ssgi.projection[0].x, ssgi.projection[1].y);
                vec3 v = normalize(vec3(-xy, center.w));
                float NoV = clamp(dot(mat3(uScene.camera) * center.xyz, v), 0.0001, 1.0);
                skyResponse *= pbrDiffuseIblWeight(fresnel, metal, roughnessOrAo, NoV) * surface.r;
            }
        } else {
            // Layered receivers store the front diffuse response and AO separately.
            skyResponse *= roughnessOrAo;
        }
        vec4 incoming = upsample(pixel, center);
        bounced = diffuseResponse * incoming.rgb * ssgi.strength * material.a;
        if (screenSky()) {
            // Guided histories store open sky directly. Classic RTGI and
            // screen-space methods store the complementary blocked fraction.
            visibility = clamp(rtgiGuided() ? incoming.a : 1.0 - incoming.a, 0.0, 1.0);
            vec3 direction = environmentDirection(center.xyz, uScene.iblParams.w);
            vec3 irradiance = environmentColor(textureLod(uDiffuseEnvironment, direction, 0.0).rgb, uScene.environmentTint);
            // Unified diffuse sky replaces the old per-scene diffuse
            // multiplier. The primary pass already withheld this lobe.
            float diffuseGain = unified ? 1.0 : uScene.iblParams.y;
            vec3 ambient = irradiance * skyResponse * (material.a * uScene.iblParams.x * diffuseGain);
            sky = ambient * (visibility * ssgi.viewAxes[0].w * uScene.deferredSky);
            if (!indirectOnly) sky += ambient * (1.0 - uScene.deferredSky);
        }
    }
    if (indirectOnly) {
        vec3 debug = ssgi.frame == 3u ? vec3(visibility) : ssgi.frame == 2u ? sky : bounced + sky;
        if (rtgiDebug() != 0u) debug = bounced;
        color.rgb = clamp(debug, vec3(0.0), vec3(65504.0));
        return;
    }

    float coverage = (ssgi.flags & 2u) != 0u ? clamp(color.a, 0.0, 1.0) : 1.0;
    if (coverage < 0.0001) return;
    // The completed, non-reflective HDR image is the source of the SSR trace.
    float ao = texelFetch(ssao, pixel, 0).r;
    vec3 hdr = composeGiSky(color.rgb, sky, visibility, ao, unified);
    color.rgb = clamp(hdr + bounced, vec3(0.0), vec3(65504.0));
}
