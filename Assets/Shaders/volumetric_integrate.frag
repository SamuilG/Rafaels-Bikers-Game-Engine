#version 450
#extension GL_EXT_scalar_block_layout : require
#extension GL_GOOGLE_include_directive : require
#include "pbr_scene.glsl"
#include "volumetric_common.glsl"

layout(location = 0) out vec4 volume;

float phaseHenyeyGreenstein(float cosine, float anisotropy) {
    float g = clamp(anisotropy, -0.95, 0.95);
    float shape = max(1.0 + g * g - 2.0 * g * cosine, 0.001);
    return (1.0 - g * g) / (12.56637061 * shape * sqrt(shape));
}

float sampleVisibility(vec3 worldPosition, float viewDepth) {
    if (uScene.directionalShadowRaster.z < 0.5 || viewDepth >= uScene.cascadeSplits.z)
        return 1.0;

    int cascade = viewDepth < uScene.cascadeSplits.x ? 0 : viewDepth < uScene.cascadeSplits.y ? 1 : 2;
    vec4 lightClip = uScene.lightVP[cascade] * vec4(worldPosition, 1.0);
    vec3 projected = lightClip.xyz / lightClip.w;
    projected.xy = projected.xy * 0.5 + 0.5;
    if (any(lessThan(projected, vec3(0.0))) || any(greaterThan(projected, vec3(1.0))))
        return 1.0;

    float receiverDepth = projected.z - uScene.directionalShadowSampling.x;
    // One hardware comparison-filtered sample per step. Explicit gradients keep
    // sampling well defined as neighboring rays enter different cascades.
    float visible = textureGrad(uShadowMap, vec4(projected.xy, float(cascade), receiverDepth),
        vec2(0.0), vec2(0.0));
    return mix(1.0, visible, uScene.directionalShadowSampling.w);
}

void main() {
    ivec2 halfPixel = ivec2(gl_FragCoord.xy);
    ivec2 fullSize = textureSize(sceneDepth, 0);
    vec4 ray = volumeRay(volumeSamplePixel(halfPixel, fullSize), fullSize);
    // Carry the ray's own depth guide alongside its scattering.
    volume = vec4(0.0, 0.0, 0.0, min(ray.w, kHalfFloatMax));

    vec3 lightRadiance = max(uScene.lightColor.rgb, vec3(0.0))
        * max(uScene.lightColor.a, 0.0) * max(fog.medium.y, 0.0);
    float lightDirectionLength = length(uScene.lightPos.xyz);
    if (ray.w <= 0.0 || fog.medium.x <= 0.0 || lightDirectionLength <= 0.0 ||
        max(max(lightRadiance.r, lightRadiance.g), lightRadiance.b) <= 0.0)
        return;

    vec3 towardLight = uScene.lightPos.xyz / lightDirectionLength;
    float cosine = clamp(dot(ray.xyz, towardLight), -1.0, 1.0);
    float phase = phaseHenyeyGreenstein(cosine, fog.medium.z);
    int stepCount = clamp(int(fog.controls.x), 1, 64);
    float stepLength = ray.w / float(stepCount);
    float stepTransmittance = volumeTransmittance(stepLength);
    float segmentWeight = 1.0 - stepTransmittance;
    // Stable screen-space dither reduces visible layers without changing over time.
    float sampleOffset = 0.25 + 0.5 * fract(52.9829189 *
        fract(dot(vec2(halfPixel), vec2(0.06711056, 0.00583715))));
    float rayViewDepth = -(uScene.camera * vec4(ray.xyz, 0.0)).z;
    float transmittance = 1.0;
    float scattering = 0.0;
    for (int step = 0; step < stepCount; ++step) {
        float distance = (float(step) + sampleOffset) * stepLength;
        vec3 position = fog.cameraPosition.xyz + ray.xyz * distance;
        scattering += transmittance * segmentWeight * sampleVisibility(position, distance * rayViewDepth);
        transmittance *= stepTransmittance;
    }
    volume.rgb = min(lightRadiance * phase * scattering, vec3(kHalfFloatMax));
}
