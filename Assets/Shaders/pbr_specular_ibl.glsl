#ifndef STEER_PBR_SPECULAR_IBL_GLSL
#define STEER_PBR_SPECULAR_IBL_GLSL

vec3 pbrSpecularIblResponse(vec4 fresnel, vec2 dfg, vec3 energyCompensation) {
    return (fresnel.rgb * dfg.x + fresnel.a * dfg.y) * energyCompensation;
}

vec3 pbrSampleSpecularEnvironment(vec3 direction, float roughness) {
    float lod = roughness * float(textureQueryLevels(uPrefilteredEnvironment) - 1);
    vec3 color = textureLod(uPrefilteredEnvironment, environmentDirection(direction, uScene.iblParams.w), lod).rgb;
    return environmentColor(color, uScene.environmentTint);
}
#endif
