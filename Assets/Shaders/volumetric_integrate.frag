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

float sampleShadow(vec3 worldPosition, int layer, float bias) {
    vec4 lightClip = uScene.lightVP[layer] * vec4(worldPosition, 1.0);
    if (lightClip.w <= 0.0) return 1.0;
    vec3 projected = lightClip.xyz / lightClip.w;
    projected.xy = projected.xy * 0.5 + 0.5;
    if (any(lessThan(projected, vec3(0.0))) || any(greaterThan(projected, vec3(1.0))))
        return 1.0;

    float mapScale = uScene.directionalShadowRaster.w;
    if (layer < 3 && mapScale > 0.0 && mapScale < 1.0) {
        vec2 halfTexel = 0.5 / vec2(textureSize(uShadowMap, 0).xy);
        projected.xy = clamp(projected.xy * mapScale, halfTexel, mapScale - halfTexel);
    }

    // One hardware comparison-filtered sample per step. Explicit gradients keep
    // sampling well defined for rays that enter different light volumes.
    return textureGrad(uShadowMap, vec4(projected.xy, float(layer), projected.z - bias),
        vec2(0.0), vec2(0.0));
}

float sunVisibility(vec3 worldPosition, float viewDepth) {
    if (uScene.directionalShadowRaster.z < 0.5 || viewDepth >= uScene.cascadeSplits.z)
        return 1.0;

    int cascade = viewDepth < uScene.cascadeSplits.x ? 0 : viewDepth < uScene.cascadeSplits.y ? 1 : 2;
    float visible = sampleShadow(worldPosition, cascade, uScene.directionalShadowSampling.x);
    return mix(1.0, visible, uScene.directionalShadowSampling.w);
}

// Intersect an interval with valueAtOrigin + rate * distance >= 0.
vec2 clipToPositive(vec2 interval, float valueAtOrigin, float rate) {
    if (rate > 0.0) interval.x = max(interval.x, -valueAtOrigin / rate);
    else if (rate < 0.0) interval.y = min(interval.y, -valueAtOrigin / rate);
    else if (valueAtOrigin < 0.0) return vec2(0.0);
    return interval;
}

vec2 spotlightInterval(VolumeRay ray, GpuLight light) {
    vec3 offset = fog.cameraPosition.xyz - light.position.xyz;
    vec3 axis = light.direction.xyz;
    float alongRay = dot(offset, ray.direction);
    float offsetSquared = dot(offset, offset);
    float range = light.direction.w;
    float sphereDiscriminant = alongRay * alongRay + range * range - offsetSquared;
    if (sphereDiscriminant <= 0.0) return vec2(0.0);
    float radiusAlongRay = sqrt(sphereDiscriminant);
    vec2 interval = vec2(max(-alongRay - radiusAlongRay, ray.start), min(-alongRay + radiusAlongRay, ray.end));
    if (interval.y <= interval.x) return vec2(0.0);

    // Intersect the forward outer cone so a narrow beam has its own sample
    // budget even when the full camera ray extends much farther.
    float axialOffset = dot(offset, axis);
    float axialRate = dot(ray.direction, axis);
    interval = clipToPositive(interval, axialOffset, axialRate);
    if (interval.y <= interval.x) return vec2(0.0);

    float outerCosSquared = light.params.y * light.params.y;
    float a = axialRate * axialRate - outerCosSquared;
    float b = axialOffset * axialRate - outerCosSquared * alongRay;
    float c = axialOffset * axialOffset - outerCosSquared * offsetSquared;
    if (a == 0.0) return clipToPositive(interval, c, 2.0 * b);
    float discriminant = b * b - a * c;
    if (discriminant <= 0.0) return a > 0.0 ? interval : vec2(0.0);

    // Stable quadratic roots for a*t*t + 2*b*t + c = 0.
    float rootDiscriminant = sqrt(discriminant);
    float q = -b - (b >= 0.0 ? rootDiscriminant : -rootDiscriminant);
    float t1 = q / a;
    float t2 = c / q;
    float entry = min(t1, t2), exit = max(t1, t2);
    if (a < 0.0) return vec2(max(interval.x, entry), min(interval.y, exit));

    // The forward half-space selects one of the two branches.
    if (axialRate > 0.0) interval.x = max(interval.x, exit);
    else interval.y = min(interval.y, entry);
    return interval;
}

vec3 integrateSun(VolumeRay ray, int stepCount, float sampleOffset) {
    vec3 lightRadiance = max(uScene.lightColor.rgb, vec3(0.0))
        * max(uScene.lightColor.a, 0.0) * max(fog.medium.y, 0.0);
    float lightDirectionLength = length(uScene.lightPos.xyz);
    if (lightDirectionLength <= 0.0 || !any(greaterThan(lightRadiance, vec3(0.0))))
        return vec3(0.0);

    // One sample per ray at cloud scale, in addition to the per-step CSM.
    if (uScene.atmosphere.sun.w > 0.0)
        lightRadiance *= cloudSunVisibility(uScene.atmosphere, fog.cameraPosition.xyz +
            ray.direction * (ray.start + 0.5 * volumeRayLength(ray)));
    vec3 towardLight = uScene.lightPos.xyz / lightDirectionLength;
    float cosine = clamp(dot(ray.direction, towardLight), -1.0, 1.0);
    float phase = phaseHenyeyGreenstein(cosine, fog.medium.z);
    float stepLength = volumeRayLength(ray) / float(stepCount);
    float stepTransmittance = volumeTransmittance(stepLength);
    float segmentWeight = 1.0 - stepTransmittance;
    float rayViewDepth = -(uScene.camera * vec4(ray.direction, 0.0)).z;
    float transmittance = 1.0;
    float scattering = 0.0;
    for (int step = 0; step < stepCount; ++step) {
        float distance = ray.start + (float(step) + sampleOffset) * stepLength;
        vec3 position = fog.cameraPosition.xyz + ray.direction * distance;
        scattering += transmittance * segmentWeight * sunVisibility(position, distance * rayViewDepth);
        transmittance *= stepTransmittance;
    }
    return lightRadiance * phase * scattering;
}

vec3 integrateSpot(VolumeRay ray, GpuLight light, int stepCount, float sampleOffset) {
    vec2 interval = spotlightInterval(ray, light);
    if (interval.y <= interval.x) return vec3(0.0);

    float stepLength = (interval.y - interval.x) / float(stepCount);
    float stepTransmittance = volumeTransmittance(stepLength);
    float segmentWeight = 1.0 - stepTransmittance;
    // Extinction still applies from the camera through unlit portions of fog.
    float transmittance = volumeTransmittance(interval.x - ray.start);
    float scattering = 0.0;
    for (int step = 0; step < stepCount; ++step) {
        float distance = interval.x + (float(step) + sampleOffset) * stepLength;
        vec3 position = fog.cameraPosition.xyz + ray.direction * distance;
        vec3 toLight = light.position.xyz - position;
        float distanceToLight = length(toLight);
        vec3 towardLight = distanceToLight > 1.0e-5 ? toLight / distanceToLight : -light.direction.xyz;
        float rangeFade = clamp(1.0 - distanceToLight / light.direction.w, 0.0, 1.0);
        float coneWidth = max(light.params.x - light.params.y, 1.0e-5);
        float coneFade = clamp((dot(towardLight, -light.direction.xyz) - light.params.y) / coneWidth, 0.0, 1.0);
        float visible = light.params.w == 2.0 ? sampleShadow(position, 3, 0.002) : 1.0;
        float cosine = clamp(dot(ray.direction, towardLight), -1.0, 1.0);
        float phase = phaseHenyeyGreenstein(cosine, fog.medium.z);
        scattering += transmittance * segmentWeight * (rangeFade * rangeFade) * coneFade * visible * phase;
        transmittance *= stepTransmittance;
    }
    vec3 lightRadiance = max(light.color.rgb, vec3(0.0)) * max(light.color.a, 0.0) * max(fog.medium.y, 0.0);
    return lightRadiance * scattering;
}

void main() {
    ivec2 volumePixel = ivec2(gl_FragCoord.xy);
    ivec2 fullSize = textureSize(sceneDepth, 0);
    vec4 clipPlane = fog.controls.w > 0.0 ? uScene.portalClipPlane : vec4(0.0);
    VolumeRay ray = volumeRay(volumeSamplePixel(volumePixel, fullSize, volumeStride()), fullSize, clipPlane);
    float length = volumeRayLength(ray);
    // Carry the ray's own depth guide alongside its scattering.
    volume = vec4(0.0, 0.0, 0.0, min(length, kHalfFloatMax));
    if (length <= 0.0 || fog.medium.x <= 0.0 || fog.medium.y <= 0.0) return;

    int stepCount = clamp(int(fog.controls.x), 1, 64);
    // Stable screen-space dither reduces visible layers without changing over time.
    float sampleOffset = 0.25 + 0.5 * fract(52.9829189 *
        fract(dot(vec2(volumePixel), vec2(0.06711056, 0.00583715))));
    uint lightMask = uint(fog.controls.z);
    vec3 scattering = (lightMask & kDirectionalBit) != 0u ? integrateSun(ray, stepCount, sampleOffset) : vec3(0.0);
    uint activeSpots = lightMask & ~kDirectionalBit;
    while (activeSpots != 0u) {
        int index = findLSB(activeSpots);
        activeSpots &= activeSpots - 1u;
        scattering += integrateSpot(ray, uScene.lights[index], stepCount, sampleOffset);
    }
    volume.rgb = min(scattering, vec3(kHalfFloatMax));
}
