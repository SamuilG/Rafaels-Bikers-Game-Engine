#version 450

layout(location = 0) in vec2 uv;
layout(set = 0, binding = 0) uniform sampler2D sceneHdr;
layout(set = 0, binding = 1) uniform sampler2D sceneMetadata;
layout(set = 0, binding = 2) uniform sampler2D sceneSsr;
layout(set = 0, binding = 3) uniform sampler2D sceneAo;
layout(push_constant) uniform MeterParameters { uint flags; } pc;
layout(location = 0) out float logLuminance;

void main() {
    const float invalidSample = -100.0;
    logLuminance = invalidSample;
    ivec2 metadataSize = textureSize(sceneMetadata, 0);
    ivec2 maskPixel = clamp(ivec2(uv * vec2(metadataSize)), ivec2(0), metadataSize - 1);
    if (texelFetch(sceneMetadata, maskPixel, 0).a > 1.5) return;

    vec4 scene = textureLod(sceneHdr, uv, 0);
    if ((pc.flags & 1u) != 0u) {
        if (isnan(scene.a) || isinf(scene.a) || scene.a < 0.0001) return;
        // Editor backdrop pixels are presented over paper after tone mapping.
        scene.rgb /= min(scene.a, 1.0);
    }
    if ((pc.flags & 2u) != 0u) {
        vec4 reflection = textureLod(sceneSsr, uv, 0);
        scene.rgb = mix(scene.rgb * textureLod(sceneAo, uv, 0).r, reflection.rgb, reflection.a);
    }
    if (any(isnan(scene.rgb)) || any(isinf(scene.rgb))) return;
    float luminance = dot(max(scene.rgb, vec3(0.0)), vec3(0.2126, 0.7152, 0.0722));
    logLuminance = log2(clamp(luminance, exp2(-16.0), exp2(16.0)));
}
