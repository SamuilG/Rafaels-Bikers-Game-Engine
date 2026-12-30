#ifndef STEER_PBR_SCENE_GLSL
#define STEER_PBR_SCENE_GLSL
#include "sky_clouds.glsl"
struct GpuLight {
    vec4 position;  // xyz: position/direction, w: type (0:Dir, 1:Point, 2:Spot)
    vec4 color;     // rgb: color, a: intensity
    vec4 direction; // xyz: direction, w: range
    vec4 params;    // x: cosInner, y: cosOuter, z: specularMultiplier, w: pad
};

layout( scalar, set = 0, binding = 0 ) uniform UScene
{
    mat4 camera;      // Offset: 0
    mat4 projection;  // Offset: 64
    mat4 projCam;     // Offset: 128
    vec4 cameraPos;   // Offset: 192
    GpuLight lights[16]; // Offset: 208, Size: 16 * 64 = 1024. End: 1232

    vec4 lightPos;    // Offset: 1232
    vec4 lightColor;  // Offset: 1248

    uint lightCount;
    uint renderMode;
    uint iblEnabled;
    float deferredSky;

    mat4 lightVP[4];
    vec4 cascadeSplits;
    vec4 portalClipPlane;
    vec4 iblParams;       // global / diffuse / specular strength, rotation in radians
    vec4 environmentTint; // RGB multiplier and saturation
    vec4 directionalShadowSampling;
    vec4 directionalShadowRaster;
    vec4 checkpointCenterAndRadius;
    vec4 checkpointShape;
    vec4 checkpointTiming; // x: seconds since placement, y: frozen pose radius
    layout(offset = 2208) vec4 occlusionTargetAndRadius;
    layout(offset = 2224) AtmosphereData atmosphere;
    layout(offset = 2320) uint sampledDiffuseMask;
    layout(offset = 2324) uint localVisibilityMask; // Low 16 light slots, high 16 penumbra settings
    layout(offset = 2328) float localVisibilityDistance;
    layout(offset = 2332) uint localVisibilityQuality;
} uScene;

layout( set = 0, binding = 1 ) uniform sampler2DArrayShadow uShadowMap;

// ==========================================
// Split-sum IBL resources, matching scene descriptor bindings 2–4.
// ==========================================
layout(set = 0, binding = 2) uniform samplerCube uPrefilteredEnvironment;
layout(set = 0, binding = 3) uniform samplerCube uDiffuseEnvironment;
layout(set = 0, binding = 4) uniform sampler2D uBrdfLut;
#endif
