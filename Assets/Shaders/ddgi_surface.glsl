// Shared material response for directly visible and reflected DDGI receivers.
vec3 ddgiDiffuse(vec3 base, float metal, vec4 fresnel) {
    return base * ((1.0 - metal) * clamp(1.0 - fresnel.rgb, 0.0, 1.0));
}

// Return the probe term separately so sky-only diagnostics exclude the fallback.
vec3 ddgiDiffuseSky(vec3 n, vec4 sky, float coverage, vec3 response, float alpha,
                    samplerCube environment, bool isolated, out vec3 fallback) {
    // Keep the first sweep on IBL. A per-corner hand-off alone leaves dark
    // islands at the first few probes the scheduler happens to visit.
    uint cursor = grid.work.x + (localSchedule() ? 0u : grid.revision.z);
    float progress = float(grid.work.z) + float(cursor) / float(gridSize());
    float weight = grid.sky.x * coverage * smoothstep(1.0, 2.0, progress);
    vec3 gain = response * alpha * grid.environment.x * grid.environment.y;
    // Replace only the uncovered fraction of this lobe. A dark probe in a
    // fully covered cell must not bring the unoccluded sky back indoors.
    fallback = vec3(0.0);
    if (!isolated && weight < 1.0) {
        vec3 direction = environmentDirection(n, grid.environment.w);
        vec3 ambient = environmentColor(textureLod(environment, direction, 0.0).rgb, grid.tint);
        fallback = ambient * gain * (1.0 - weight);
    }
    return sky.rgb * (grid.sky.y * weight) * gain;
}
