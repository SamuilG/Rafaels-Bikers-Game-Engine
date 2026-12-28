// SSR stores the difference between the screen and environment specular terms.
vec3 applyDeferredScreenEffects(vec3 scene, vec3 specularCorrection, float ao) {
    return max(scene + specularCorrection, vec3(0.0)) * ao;
}

// Source gains before albedo, visibility, exposure and the display curve.
// Green + blue (before encoding) equals the one available diffuse sky gain.
vec3 giGainView(float bounce, float sky, float coverage) {
    vec3 gains = vec3(bounce, sky * coverage, sky * (1.0 - coverage));
    return gains / (1.0 + gains);
}

// AO and the GI visibility estimate can see the very same corner. Keep
// the stronger occluder instead of multiplying the two visibilities.
// Traced sky already includes visibility, so only apply the residual.
vec3 composeGiSky(vec3 scene, vec3 sky, float visibility, float ao, bool unified) {
    if (!unified) return applyDeferredScreenEffects(scene + sky, vec3(0), ao);
    float residual = visibility > ao ? ao / max(visibility, 1e-5) : 1.0;
    return applyDeferredScreenEffects(scene, vec3(0), ao) + sky * residual;
}
