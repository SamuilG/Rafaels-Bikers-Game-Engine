#version 450

layout(set = 0, binding = 0) uniform sampler2D uSource;
layout(push_constant) uniform Reduction { uint level; } pc;
layout(location = 0) out vec2 oDepthRange;

vec2 gatherRange(vec2 uv) {
    vec4 samples = textureGather(uSource, uv, 0);
    return vec2(min(min(samples.x, samples.y), min(samples.z, samples.w)),
                max(max(samples.x, samples.y), max(samples.z, samples.w)));
}

vec2 merge(vec2 a, vec2 b) {
    return vec2(min(a.x, b.x), max(a.y, b.y));
}

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    if (pc.level == 0) {
        vec2 inverseExtent = 1.0 / vec2(textureSize(uSource, 0));
        // The sampler clamps padded taps to the native depth edge.
        vec2 base = vec2(pixel * 4 + 1);
        oDepthRange = merge(merge(gatherRange(base * inverseExtent),
                                 gatherRange((base + vec2(2, 0)) * inverseExtent)),
                            merge(gatherRange((base + vec2(0, 2)) * inverseExtent),
                                  gatherRange((base + vec2(2, 2)) * inverseExtent)));
    } else {
        ivec2 base = pixel * 2;
        oDepthRange = merge(merge(texelFetch(uSource, base, 0).rg,
                                 texelFetch(uSource, base + ivec2(1, 0), 0).rg),
                            merge(texelFetch(uSource, base + ivec2(0, 1), 0).rg,
                                  texelFetch(uSource, base + ivec2(1, 1), 0).rg));
    }
}
