#version 450
#extension GL_GOOGLE_include_directive : require
#define SUN_VIEW_BINDING 6
#include "sun_view.glsl"

layout(set = 0, binding = 5) uniform sampler2D sceneDepth;
layout(location = 0) out vec2 v2fTexCoord;
layout(location = 1) flat out vec4 flareSource; // UV, aspect, apparent radius in screen heights
layout(location = 2) flat out vec3 flareLight;
layout(location = 3) flat out vec2 flareOptics;

// A projected disk, sampled once per full-screen vertex. This preserves the
// partial eclipse at roof lines without doing a depth gather at every pixel.
float uncoveredSun(vec3 sun, vec4 clip, vec2 correction) {
    vec3 axis = abs(sun.y) < 0.96 ? vec3(0,1,0) : vec3(1,0,0);
    vec3 right = normalize(cross(sun, axis));
    vec3 up = cross(right, sun);
    mat4 project = sky.projCam;
    vec4 dx = project * vec4(right * sky.sunDisk.x, 0.0);
    vec4 dy = project * vec4(up * sky.sunDisk.x, 0.0);
    ivec2 size = textureSize(sceneDepth, 0);
    float visible = 0.0;
    const int count = 48;
    vec2 angle = vec2(1.0, 0.0);
    for (int i = 0; i < count; ++i) {
        vec2 p = angle * sqrt((float(i) + 0.5) / float(count));
        angle = mat2(-0.737369, 0.675490, -0.675490, -0.737369) * angle;
        vec4 sampleClip = clip + dx * p.x + dy * p.y;
        vec2 uv = 0.5 + 0.5 * (sampleClip.xy / sampleClip.w + correction);
        ivec2 pixel = ivec2(floor(uv * vec2(size)));
        if (any(lessThan(pixel, ivec2(0))) || any(greaterThanEqual(pixel, size))) continue;
        if (texelFetch(sceneDepth, pixel, 0).r >= 1.0) visible += 1.0;
    }
    return smoothstep(0.0, 1.0, visible / float(count));
}

void main() {
    v2fTexCoord = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(2.0 * v2fTexCoord - 1.0, 0.0, 1.0);
    flareSource = vec4(0.0);
    flareLight = vec3(0.0);
    flareOptics = sky.sunLens.xy;
    if (sky.sunDisk.w <= 0.0 || !sunAboveHorizon()) return;
    vec3 sun = sky.lightPos.xyz;
    vec4 clip = sky.projCam * vec4(sun, 0.0);
    if (clip.w <= 0.0001) return;
    // Native depth is jittered. DLSS reconstructs stable depth. Deferred TAA
    // and DLSS have already resolved color when the composite is recorded.
    vec2 jitterCorrection = sky.projection[2].xy;
    vec2 uv = 0.5 + 0.5 * (clip.xy / clip.w + (sky.sunLens.w > 0.5 ? jitterCorrection : vec2(0.0)));
    vec2 bounds = min(uv, 1.0 - uv);
    float fade = smoothstep(0.0, 0.055, min(bounds.x, bounds.y));
    if (fade <= 0.0) return;
    float visible = uncoveredSun(sun, clip, sky.sunLens.w > 1.5 ? jitterCorrection : vec2(0.0));
    if (visible <= 0.0) return;
    if (sky.atmosphere.sun.w > 0.0) {
        CloudProfile clouds = cloudProfile(sky.atmosphere, sky.cameraPos.xyz, sun);
        visible *= celestialVisibility(clouds.depth, sun.y);
    }
    float aspect = abs(sky.projection[1][1] / sky.projection[0][0]);
    float radius = 0.5 * abs(sky.projection[1][1]) * sky.sunDisk.x / clip.w;
    flareSource = vec4(uv, aspect, radius);
    vec3 source = environmentColor(solarSource(), sky.environmentTint);
    flareLight = source * (max(sky.iblParams.x, 0.0) * sky.sunLens.z * sky.sunDisk.w * fade * visible);
}
