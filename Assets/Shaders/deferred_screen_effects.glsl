// SSR stores the difference between the screen and environment specular terms.
vec3 applyDeferredScreenEffects(vec3 scene, vec3 specularCorrection, float ao) {
    return max(scene + specularCorrection, vec3(0.0)) * ao;
}
