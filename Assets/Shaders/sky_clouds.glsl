#ifndef STEER_SKY_CLOUDS_GLSL
#define STEER_SKY_CLOUDS_GLSL

// Shared with the live sky, the captured environment and direct lighting.
struct AtmosphereData {
    vec4 sun;         // Unit vector towards the sun, enabled
    vec4 scattering;  // Rayleigh, aerosol, ozone and solar irradiance multipliers
    vec4 clouds;      // Coverage, optical density, altitude (m), shadow strength
    vec4 wind;        // Advection in world XZ (m)
};

float cloudNoise(vec2 p) {
    ivec2 cell = ivec2(floor(p));
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    // Compute the four lattice values together. Integer keys avoid a dependency
    // on screen coordinates, including along cubemap seams and in shadow rays.
    const uint dx = 1597334677u, dz = 3812015801u;
    uvec4 h = uint(cell.x) * dx + uint(cell.y) * dz + uvec4(0u, dx, dz, dx + dz);
    h = (h ^ (h >> 16u)) * 0x7feb352du;
    h = (h ^ (h >> 15u)) * 0x846ca68bu;
    h ^= h >> 16u;
    vec4 v = vec4(h) * (1.0 / 4294967296.0);
    vec2 r = mix(v.xz, v.yw, f.x);
    return mix(r.x, r.y, f.y);
}

// Intersect a curved cloud deck above a local ground plane. The rationalized
// distance stays finite near the horizon. Both camera and light rays sample the
// same world-anchored footprint, even when looking through a portal.
vec2 cloudFootprint(AtmosphereData a, vec3 origin, vec3 ray) {
    float height = max(a.clouds.z - origin.y, 0.0);
    float t = 2.0 * height / max(ray.y + sqrt(ray.y * ray.y + 2.0 * height / 6360000.0), 1e-5);
    return (origin.xz + ray.xz * t - a.wind.xy) * (1.0 / 1450.0) + vec2(13.2, 7.7);
}

// Rotated octave axes break up the regular grid of the noise lattice.
const mat2 cloudOctave = mat2(1.66, 1.27, -1.27, 1.66);
float cloudWeather(vec2 p) {
    float field = cloudNoise(p) * 0.53;
    p = cloudOctave * p;
    field += cloudNoise(p) * 0.29;
    return field + cloudNoise(cloudOctave * p) * 0.18;
}

float cloudDepth(AtmosphereData a, float field) {
    float excess = field - mix(0.96, -0.04, a.clouds.x);
    return a.clouds.y * smoothstep(-0.065, 0.15, excess) *
           (1.35 + 6.0 * max(excess, 0.0)) * smoothstep(0.0, 0.08, a.clouds.x);
}

float cloudSunVisibility(AtmosphereData a, vec3 worldPos) {
    if (a.sun.w == 0.0 || a.sun.y <= 0.0 || worldPos.y >= a.clouds.z ||
        a.clouds.x <= 0.0 || a.clouds.y <= 0.0 || a.clouds.w <= 0.0) return 1.0;
    float depth = cloudDepth(a, cloudWeather(cloudFootprint(a, worldPos, a.sun.xyz)));
    float strength = a.clouds.w * smoothstep(0.0, 0.08, a.sun.y);
    return mix(1.0, exp(-depth / max(a.sun.y, 0.25)), strength);
}
#endif
