layout(set = 0, binding = 0) uniform sampler2D ssgiDepth;
layout(set = 0, binding = 1) uniform sampler2D ssgiNormal;
layout(set = 0, binding = 2) uniform sampler2D ssgiBright;

layout(push_constant) uniform SsgiParameters {
    mat4 projection;
    vec4 viewAxes[3];
    float radius;
    float strength;
    uint frame;
    // Bits 0–3: history, backdrop, indirect only, visibility slices.
    // Bits 8–15: ray or slice count, 16–23: slice steps, 24–31: slice thickness in tenths.
    uint flags;
} ssgi;

ivec2 ssgiSize() { return textureSize(ssgiDepth, 0); }
ivec2 ssgiFullPixel(ivec2 halfPixel) { return min(halfPixel * 2 + 1, ssgiSize() - 1); }
vec2 ssgiUv(ivec2 pixel) { return (vec2(pixel) + 0.5) / vec2(ssgiSize()); }

float linearDepth(float depth) {
    mat4 p = ssgi.projection;
    return abs((p[3][2] - depth * p[3][3]) / (depth * p[2][3] - p[2][2]));
}

vec4 surfaceGuide(ivec2 pixel) {
    float depth = texelFetch(ssgiDepth, pixel, 0).r;
    vec3 normal = texelFetch(ssgiNormal, pixel, 0).xyz;
    if (depth >= 1.0 || dot(normal, normal) < 0.25 || texelFetch(ssgiBright, pixel, 0).a > 1.5)
        return vec4(0.0);
    return vec4(normalize(normal), min(linearDepth(depth), 65504.0));
}

float guideWeight(vec4 center, vec4 neighbor) {
    if (center.w <= 0.0 || neighbor.w <= 0.0) return 0.0;
    float difference = abs(center.w - neighbor.w);
    float depthLimit = max(0.035, center.w * 0.04);
    return (1.0 - smoothstep(0.0, depthLimit, difference)) *
        smoothstep(0.75, 0.98, dot(center.xyz, neighbor.xyz));
}
