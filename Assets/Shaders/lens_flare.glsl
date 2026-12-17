#ifndef STEER_LENS_FLARE_GLSL
#define STEER_LENS_FLARE_GLSL

layout(location = 1) flat in vec4 flareSource;
layout(location = 2) flat in vec3 flareLight;
layout(location = 3) flat in vec2 flareOptics;

// Slightly rounded six-sided aperture with a chromatic rim. Positive and
// negative image distances place ghosts on either side of the optical axis.
vec3 irisGhost(vec2 delta, float radius, vec3 coating, float softness) {
    vec2 q = abs(delta) / radius;
    if (max(q.x, q.y) > 2.0) return vec3(0.0);
    float aperture = max(q.y, dot(q, vec2(0.8660254, 0.5)));
    float d = mix(aperture, length(q), 0.46);
    vec3 edge = vec3(d) - vec3(1.035, 1.0, 0.952);
    vec3 rim = exp2(-edge * edge * 95.0);
    vec3 body = 1.0 - smoothstep(vec3(-softness), vec3(softness), edge);
    return coating * (0.38 * rim + body * (0.32 + 0.53 * min(d * d, 1.0)));
}

vec3 lensFlare(vec2 uv) {
    if (max(max(flareLight.r, flareLight.g), flareLight.b) < 0.00001) return vec3(0.0);
    vec2 metric = vec2(flareSource.z, 1.0);
    vec2 axis = (flareSource.xy - 0.5) * metric;
    vec2 p = (uv - 0.5) * metric;
    vec2 delta = p - axis;
    float r2 = dot(delta, delta);
    float r = sqrt(r2);
    float scale = clamp(0.85 + flareSource.w * 45.0, 0.9, 1.9);
    vec3 glow = vec3(1.0, 0.85, 0.66) * (0.22 / (1.0 + 540.0 * r2) + 0.034 / (1.0 + 19.0 * r2));
    if (flareOptics.y > 0.0) {
        // Six diffraction spikes and a thin horizontal streak.
        float x = abs(delta.x);
        float y = abs(delta.y);
        float blade = min(y, abs(0.8660254 * x - 0.5 * y));
        float spikes = exp2(-36.0 * r / scale - blade / (0.00065 + 0.025 * r));
        float streak = exp2(-8.0 * x / scale - 460.0 * y / scale);
        glow += flareOptics.y * (vec3(1.0, 0.85, 0.65) * (0.6 * spikes) +
                                 vec3(0.82, 0.9, 1.0) * (0.23 * streak));
    }
    if (flareOptics.x > 0.0) {
        vec3 ghosts = irisGhost(p - axis * 0.58, 0.022 * scale, vec3(0.026, 0.050, 0.044), 0.35);
        ghosts += irisGhost(p - axis * 0.26, 0.047 * scale, vec3(0.042, 0.020, 0.009), 0.54);
        ghosts += irisGhost(p + axis * 0.34, 0.032 * scale, vec3(0.012, 0.042, 0.067), 0.21);
        ghosts += irisGhost(p + axis * 0.67, 0.014 * scale, vec3(0.085, 0.047, 0.010), 0.35);
        ghosts += irisGhost(p + axis * 1.16, 0.097 * scale, vec3(0.032, 0.013, 0.044), 0.40);
        vec3 arc = vec3(length(p + axis * 0.08)) - length(axis) * vec3(0.90, 0.945, 0.98);
        ghosts += vec3(0.022, 0.018, 0.025) * exp2(-2100.0 * arc * arc) *
            smoothstep(0.0, 0.06, -dot(axis, p));
        glow += ghosts * (flareOptics.x * smoothstep(0.025, 0.24, length(axis)));
    }
    return flareLight * glow;
}
#endif
