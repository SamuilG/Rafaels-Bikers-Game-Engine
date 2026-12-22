#include "checkpoint_wave.glsl"

layout( location = 0 ) in vec3 iPosition;
layout( location = 1 ) in vec2 iTexCoord;
layout( location = 2 ) in vec3 iNormal;

struct GpuLight {
    vec4 position;
    vec4 color;
    vec4 direction;
    vec4 params;
};

layout( scalar, set = 0, binding = 0 ) uniform UScene
{
	mat4 camera;
	mat4 projection;
	mat4 projCam;
	vec4 cameraPos;
	GpuLight lights[16];
	vec4 lightPos;
	vec4 lightColor;
	uint lightCount;
	uint renderMode;
	uint iblEnabled;
	uint _pad1;
	mat4 lightVP[4];      // CSM cascade light-view-proj matrices
	vec4 cascadeSplits;   // view-space split depths
	vec4 portalClipPlane;
	layout(offset = 1632) vec4 checkpointCenterAndRadius;
	vec4 checkpointShape;
	vec4 checkpointTiming;
} uScene;

layout( location = 0 ) out vec2 v2fTexCoord;
layout( location = 1 ) out vec3 v2fNormal;
layout( location = 2 ) out vec3 v2fPos;
layout(location = 3) out vec4 v2fCheckpoint;
layout(location = 4) flat out float v2fCoverage;

layout(push_constant) uniform PushConstants {
    mat4 transform;
    vec4 baseColorFactor;
    vec4 emissiveFactor;
    float metallicFactor;
    float roughnessFactor;
    float alphaCutoff;
    uint drawFlags;
    vec4 clipPlane;
} pc;

#ifdef INSTANCED
layout(location = 3) in mat4 objectToWorld;
#else
#define objectToWorld pc.transform
#endif

void main()
{
	v2fTexCoord = iTexCoord;
	v2fCoverage = 1.0;

	v2fNormal = normalize(mat3(objectToWorld) * iNormal);
	// Pass original normal
	// object space = world space for static

	vec4 worldPos = objectToWorld * vec4(iPosition, 1.f);
	v2fCheckpoint = vec4(0.0);
	if ((pc.drawFlags & checkpointWaveDrawBit) != 0u) {
		vec4 displaced = displaceCheckpointVertex(worldPos.xyz, uScene.checkpointCenterAndRadius,
			uScene.checkpointShape, uScene.checkpointTiming.xy);
		v2fCheckpoint = vec4(worldPos.xyz - uScene.checkpointCenterAndRadius.xyz, displaced.w);
		worldPos.xyz = displaced.xyz;
	}
	v2fPos = worldPos.xyz;

	gl_Position = uScene.projCam * worldPos;
}
