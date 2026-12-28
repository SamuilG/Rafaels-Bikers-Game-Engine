// Shared material response for directly visible and reflected DDGI receivers.
vec3 ddgiDiffuse(vec3 base, float metal, vec4 fresnel) {
    return base * ((1.0 - metal) * clamp(1.0 - fresnel.rgb, 0.0, 1.0));
}

float ddgiSkyWeight(float coverage) {
    // Keep the first sweep on IBL. A per-corner hand-off alone leaves dark
    // islands at the first few probes the scheduler happens to visit.
    uint cursor = grid.work.x + (localSchedule() ? 0u : grid.revision.z);
    float progress = float(grid.work.z) + float(cursor) / float(gridSize());
    return grid.sky.x * coverage * smoothstep(1.0, 2.0, progress);
}

// The probe sky is a diffuse irradiance lobe, like the local bounce.
// Only the legacy cubemap fallback uses its original angle-dependent response.
vec3 ddgiDiffuseSky(vec3 n, vec4 sky, float coverage, vec3 diffuse, vec3 iblResponse, float alpha,
                    samplerCube environment, bool isolated, out vec3 fallback) {
    float weight = ddgiSkyWeight(coverage);
    float gain = alpha * grid.environment.x * grid.environment.y;
    // Replace only the uncovered fraction of this lobe. A dark probe in a
    // fully covered cell must not bring the unoccluded sky back indoors.
    fallback = vec3(0.0);
    if ((!isolated || unifiedLighting()) && weight < 1.0) {
        vec3 direction = environmentDirection(n, grid.environment.w);
        vec3 ambient = environmentColor(textureLod(environment, direction, 0.0).rgb, grid.tint);
        fallback = ambient * (unifiedLighting() ? diffuse : iblResponse) * (gain * (1.0 - weight));
    }
    return sky.rgb * diffuse * (grid.sky.y * weight * gain);
}
