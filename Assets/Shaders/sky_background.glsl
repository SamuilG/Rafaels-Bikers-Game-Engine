vec3 visibleSun(vec3 direction, float pixel) {
    if (!sunAboveHorizon() || direction.y <= 0.0 || sky.sunDisk.y <= 0.0) return vec3(0.0);
    // Chord distance stays well conditioned for sub-degree apparent sizes.
    float d = length(direction - sky.lightPos.xyz);
    float radius = sky.sunDisk.x;
    float aa = max(pixel * 0.58, 0.00001);
    float disk = 1.0 - smoothstep(radius - aa, radius + aa, d);
    float r = d / radius;
    float limb = 0.55 + 0.45 * sqrt(max(0.0, 1.0 - r * r));
    float halo = 0.0;
    if (r < 45.0 && sky.sunDisk.z > 0.0) {
        float edge = max(r - 1.0, 0.0);
        halo = (2.6 * exp(-1.5 * edge) + 0.43 / (1.0 + 0.09 * edge * edge))
            * (1.0 - smoothstep(25.0, 45.0, r)) * sky.sunDisk.z;
    }
    return solarSource() * sky.sunDisk.y * (70.0 * disk * limb + halo);
}
