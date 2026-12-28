void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    Receiver r;
    correction = vec4(0);
    if (pc.trace.z <= 0.0 && pc.mode.y == 0u) return;
    if (!readReceiver(pixel, r)) return;
#ifdef REFLECTION_QUALITY
    if (pc.mode.y >= 3u && pc.mode.y != 7u) {
        correction = diagnostic(pixel);
        return;
    }
#endif
    vec3 offset = receiverOffset(pixel, r.depth);
    vec4 screen = screenHit(pixel);
    Estimate ray = Estimate(vec3(0), 0.0, 0.0);
    float screenWeight = screen.a;
#ifdef REFLECTION_QUALITY
    float screenMix = 0.0;
    if (screen.a < 0.999) ray = gatherRay(pixel, r, offset, screen.a, screenMix);
    if (screenMix > 0.0) {
        // The filter already includes h * screen + (1-h) * ray. Solve
        // for the remaining live contribution so SSR is never added twice.
        // A thin receiver can have no matching half-resolution taps.
        // Never deduct a share the gathered history could not supply.
        float h = min(min(ray.coverage, screenWeight), screenMix);
        screenWeight = (screenWeight - h) / (1.0 - h);
    }
#else
    if (screen.a < 0.999) ray = gatherRay(pixel, r, offset);
#endif
    float rayWeight = (1.0 - screenWeight) * ray.coverage;
    float coverage = screenWeight + rayWeight;
    vec3 incoming = screen.rgb * screenWeight + ray.radiance * rayWeight;
    if (pc.mode.y == 7u) {
        correction = vec4(incoming, 1.0);
        return;
    }
    if (pc.mode.y == 1u) {
        vec3 source = vec3(0.0,0.75,1.0)*screenWeight + vec3(1.0,0.32,0.015)*rayWeight;
        if (uScene.iblEnabled != 0u) source += vec3(0.02,0.08,0.8) * (1.0 - coverage);
        correction = vec4(source, 1.0);
        return;
    }
    if (pc.mode.y == 2u) {
        float d = ray.distance;
        correction = vec4(mix(vec3(1.0,0.8,0.15), vec3(0.03,0.1,0.75), d) * rayWeight, 1.0);
        return;
    }
    if (coverage <= 0.0 || pc.trace.z <= 0.0) return;

    vec4 base = texelFetch(albedo, pixel, 0);
    float metal = texelFetch(emissiveMetal, pixel, 0).a;
    vec3 V = normalize(-offset);
    vec3 response;
    if (r.material.r < 0.0) {
        response = pbrUnpackRgb4(metal);
        response *= response;
    } else {
        vec4 fresnel = pbrFresnelTerms(base.rgb, metal, pbrUnpackDielectric(r.material.gba));
        vec2 dfg = textureLod(uBrdfLut, vec2(clamp(dot(r.normal,V),0.0001,1.0), r.roughness), 0.0).rg;
        response = pbrSpecularIblResponse(fresnel, dfg, pbrEnergyCompensation(fresnel.rgb,dfg));
        response *= r.material.r;
    }
    // Both paths replace exactly one copy of the receiver's environment term.
    // A miss leaves the original GGX IBL untouched, even at strength > 1.
    vec3 environment = vec3(0);
    if (uScene.iblEnabled != 0u)
        environment = pbrSampleSpecularEnvironment(reflect(-V,r.normal), r.roughness)
            * max(uScene.iblParams.z,0.0) * max(uScene.iblParams.x,0.0);
    float fade = 1.0 - smoothstep(0.5 * pc.trace.x, pc.trace.x, r.roughness);
    float replace = min(1.0,pc.trace.z) * coverage;
    vec3 delta = (pc.trace.z * incoming - environment * replace) * response * (fade * base.a);
    correction = vec4(clamp(delta,-65504.0,65504.0), fade * replace);
}
