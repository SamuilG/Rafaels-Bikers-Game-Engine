#include "ddgi_common.glsl"
#include "ddgi_sampling.glsl"
#include "ddgi_surface.glsl"

// Evaluate the material at the secondary hit. The caller handles direct
// light, emission, specular IBL and traditional diffuse IBL with legacy sky.
vec3 ddgiReflectionIndirect(vec3 point, vec3 n, vec3 viewDir, vec3 base, vec4 fresnel,
                            float metal, float roughness, float ao) {
    bool useSky = traceSky() && grid.environment.x > 0.0 && grid.environment.y > 0.0;
    if ((grid.settings.w <= 0.0 && !useSky) || metal >= 1.0 || all(equal(base, vec3(0))))
        return vec3(0.0);

    // Bias toward the reflector, even when the hit is behind the camera.
    vec3 towardEye = grid.eye.w > 0.0 ? viewDir : vec3(0);
    vec4 sky;
    float coverage;
    vec3 local = gatherIrradiance(point, n, towardEye, true, sky, coverage);
    vec3 diffuse = ddgiDiffuse(base, metal, fresnel);
    vec3 indirect = local * diffuse * grid.settings.w;
    if (useSky) {
        float NoV = clamp(dot(n, viewDir), 0.0001, 1.0);
        vec3 response = base * pbrDiffuseIblWeight(fresnel, metal, roughness, NoV);
        vec3 fallback;
        indirect += ddgiDiffuseSky(n, sky, coverage, diffuse, response, ao, uDiffuseEnvironment, false, fallback);
        indirect += fallback;
    }
    return indirect;
}
