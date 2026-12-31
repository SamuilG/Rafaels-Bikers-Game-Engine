#ifndef STEER_SUN_VIEW_GLSL
#define STEER_SUN_VIEW_GLSL
#include "atmosphere.glsl"
#include "environment.glsl"

// SceneUniform contains the final world-space primary directional light,
// including the physical atmosphere's spectral extinction when enabled.
#ifndef SUN_VIEW_SET
#define SUN_VIEW_SET 0
#endif
layout(set = SUN_VIEW_SET, binding = SUN_VIEW_BINDING) uniform SunView {
    layout(offset = 64) mat4 projection;
    layout(offset = 128) mat4 projCam;
    layout(offset = 192) vec4 cameraPos;
    layout(offset = 1232) vec4 lightPos;
    layout(offset = 1248) vec4 lightColor;
    layout(offset = 1568) vec4 iblParams;
    layout(offset = 1584) vec4 environmentTint;
    layout(offset = 2224) AtmosphereData atmosphere;
    layout(offset = 2288) vec4 sunDisk;
    layout(offset = 2304) vec4 sunLens;
} sky;

bool sunAboveHorizon() {
    return sky.sunDisk.x > 0.0 && sky.lightPos.y > 0.0 && sky.lightColor.a > 0.0;
}

vec3 solarSource() {
    return max(sky.lightColor.rgb, vec3(0.0)) * (sky.lightColor.a / 2.5);
}
#endif
