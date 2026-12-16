#version 450

layout(set = 0, binding = 8) uniform sampler2D depthMap;
layout(location = 0) in vec2 disc;
layout(location = 1) flat in vec3 tint;
layout(location = 2) flat in uint detail;
layout(location = 0) out vec4 color;

void main() {
    float r2 = dot(disc, disc);
    if (r2 > 1.0) discard;
    // The HDR pass samples the jittered G-buffer depth and never writes depth.
    float depth = texelFetch(depthMap, ivec2(gl_FragCoord.xy), 0).r;
    if (gl_FragCoord.z > depth) discard;

    vec3 normal = vec3(disc, sqrt(max(0.0, 1.0 - r2)));
    vec3 light = normalize(vec3(-0.4, -0.55, 0.8));
    float diffuse = max(0.0, dot(normal, light));
    float specular = pow(max(0.0, dot(normal, normalize(light + vec3(0, 0, 1)))), 32.0);
    vec3 shaded = tint * (0.32 + 0.68 * diffuse) + vec3(0.065 * specular);
    // Keep the white ring below the bloom threshold in the default HDR setup.
    vec3 rim = detail != 0u ? vec3(0.20) : vec3(0.003);
    color = vec4(mix(shaded, rim, smoothstep(0.57, 0.88, r2)), 1.0);
}
