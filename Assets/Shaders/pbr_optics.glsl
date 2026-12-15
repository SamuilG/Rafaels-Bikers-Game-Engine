// Thin-film interference and refraction for the optical material layer.
float pbrFifth(float x) { float y = x * x; return y * y * x; }
float pbrMax(vec3 v) { return max(v.x, max(v.y, v.z)); }

// Air / film / effective substrate. Sum repeated, coherent interface
// reflections using the Airy formula at three representative wavelengths.
// The sign of each amplitude includes the half-wave phase reversal.
vec3 filmReflectance(vec3 f0, float cosine, vec2 film) {
    float nf = film.x;
    float ct = sqrt(max(0.0, 1.0 - (1.0 - cosine * cosine) / (nf * nf)));
    vec3 root = sqrt(clamp(f0, vec3(0.0), vec3(0.9999)));
    vec3 ns = (1.0 + root) / (1.0 - root);
    vec3 cs = sqrt(max(vec3(0.0), 1.0 - (1.0 - cosine * cosine) / (ns * ns)));
    // Preserve the angular dependence of both s and p polarization.
    vec2 a = vec2(cosine - nf * ct, nf * cosine - ct) /
        max(vec2(cosine + nf * ct, nf * cosine + ct), vec2(1e-6));
    vec3 bS = (nf * ct - ns * cs) / max(nf * ct + ns * cs, vec3(1e-6));
    vec3 bP = (ns * ct - nf * cs) / max(ns * ct + nf * cs, vec3(1e-6));
    vec3 phase = 4.0 * PI * nf * film.y * ct / vec3(650.0, 535.0, 455.0);
    // A finite sensor band suppresses nonphysical high order RGB aliasing.
    vec3 interference = 2.0 * cos(phase) * exp(-0.00125 * phase * phase);
    vec3 s = a.x * bS, p = a.y * bP;
    vec3 rs = (a.x*a.x + bS*bS + s * interference) / max(1.0 + s*s + s * interference, vec3(1e-5));
    vec3 rp = (a.y*a.y + bP*bP + p * interference) / max(1.0 + p*p + p * interference, vec3(1e-5));
    return clamp(0.5 * (rs + rp), 0.0, 1.0);
}

vec3 volumeTransmittance(float distanceInMedium) {
    if (distanceInMedium <= 0.0 || uMaterial.volume.z <= 0.0) return vec3(1.0);
    return pow(uMaterial.absorption.rgb, vec3(distanceInMedium / uMaterial.volume.z));
}

vec3 transmittedEnvironment(vec3 dir, float roughness) {
    return uScene.iblEnabled == 0 ? vec3(0.0) :
        pbrSampleSpecularEnvironment(dir, roughness) * max(uScene.iblParams.x, 0.0);
}

vec3 glassRadiance(vec3 N, vec3 V, float roughness, float thickness) {
    float ior = uMaterial.strengths.w;
    vec3 ray = thickness > 0.0 ? refract(-V, faceforward(N, -V, N), 1.0 / ior) : -V;
    float blur = roughness * clamp((ior - 1.0) * 2.0, 0.0, 1.0);
    vec3 background = transmittedEnvironment(ray, blur);
#ifdef PBR_TRANSPARENT
    // No feedback loop. The sampled image contains the resolved opaque HDR
    // view, before drawing any of its sorted transparent objects.
    vec4 clip = uScene.projCam * vec4(v2fPos + ray * thickness, 1.0);
    if (clip.w > 1e-6) {
        vec2 uv = 0.5 * (clip.xy / clip.w + 1.0);
        vec2 margin = min(uv, 1.0 - uv);
        float coverage = smoothstep(0.0, 0.025, min(margin.x, margin.y));
        vec3 scene = textureLod(uRefractionBackground, uv, 0.0).rgb;
        if (blur > 0.05) {
            vec2 stepUv = vec2(1.0) / vec2(textureSize(uRefractionBackground, 0));
            stepUv *= min(24.0, 0.03 * blur * blur / stepUv.y);
            vec3 sum = scene * 2.0;
            for (int i = 0; i < 8; ++i) {
                float angle = 2.39996323 * float(i);
                vec2 o = vec2(cos(angle),sin(angle)) * sqrt((float(i) + 0.5) / 8.0);
                sum += textureLod(uRefractionBackground, uv + o * stepUv, 0.0).rgb;
            }
            scene = sum * 0.1;
        }
        background = mix(background, scene, coverage);
    }
#endif
    return background * volumeTransmittance(thickness);
}
