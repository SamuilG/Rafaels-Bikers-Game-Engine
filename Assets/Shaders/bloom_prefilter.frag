#version 450

layout(set = 0, binding = 0) uniform sampler2D sceneHdr;
layout(set = 0, binding = 1) uniform sampler2D sceneMetadata;
layout(set = 0, binding = 2) uniform sampler2D sceneSsr;
layout(set = 0, binding = 3) uniform sampler2D sceneAo;
layout(push_constant) uniform Prefilter {
    float threshold;
    float softKnee;
    float peakLimit;
    uint flags;
} pc;
layout(location = 0) out vec4 bloom;

float peak(vec3 color) {
    return max(color.r, max(color.g, color.b));
}

vec3 extractTap(ivec2 pixel, ivec2 sourceSize) {
    vec2 uv = (vec2(pixel) + 0.5) / vec2(sourceSize);
    float eligibility = clamp(textureLod(sceneMetadata, uv, 0).r, 0.0, 1.0);
    if (eligibility < 0.0001) return vec3(0.0);

    vec4 scene = texelFetch(sceneHdr, pixel, 0);
    float coverage = (pc.flags & 1u) != 0u ? clamp(scene.a, 0.0, 1.0) : 1.0;
    if (coverage < 0.0001) return vec3(0.0);
    // The editor's HDR color is premultiplied at antialiased edges. Recover the
    // covered surface for the threshold, then use the separate eligibility once.
    vec3 color = scene.rgb / coverage;
    if ((pc.flags & 2u) != 0u) {
        vec4 reflection = textureLod(sceneSsr, uv, 0);
        color = mix(color * textureLod(sceneAo, uv, 0).r, reflection.rgb, reflection.a);
    }
    if (any(isnan(color)) || any(isinf(color))) return vec3(0.0);
    color = max(color, vec3(0.0));
    float brightness = peak(color);
    float knee = pc.threshold * pc.softKnee;
    float shoulder = clamp(brightness - pc.threshold + knee, 0.0, 2.0 * knee);
    float soft = shoulder * (shoulder / max(4.0 * knee, 0.0001));
    float contribution = min(pc.peakLimit, max(brightness - pc.threshold, soft));
    // A scalar gate and limit keep saturated highlights in their source hue.
    return color * (contribution / max(brightness, 0.0001)) * eligibility;
}

void main() {
    ivec2 sourceSize = textureSize(sceneHdr, 0);
    ivec2 origin = 2 * ivec2(gl_FragCoord.xy);
    vec3 sum = vec3(0.0);
    float weightSum = 0.0;
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            ivec2 pixel = origin + ivec2(x, y);
            if (any(greaterThanEqual(pixel, sourceSize))) continue;
            vec3 sampleColor = extractTap(pixel, sourceSize);
            // Reduce sparse fireflies without reducing flat-field brightness.
            float weight = 1.0 / (1.0 + 0.25 * peak(sampleColor));
            sum += sampleColor * weight;
            weightSum += weight;
        }
    }
    bloom = vec4(sum / max(weightSum, 0.0001), 1.0);
}
