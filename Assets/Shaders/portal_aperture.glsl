const float portalRadius = 1.12;

float PortalHash(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float PortalNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);

    float a = PortalHash(i);
    float b = PortalHash(i + vec2(1.0, 0.0));
    float c = PortalHash(i + vec2(0.0, 1.0));
    float d = PortalHash(i + vec2(1.0, 1.0));

    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float PortalFbm(vec2 p) {
    float value = 0.0;
    float amplitude = 0.5;
    for (int i = 0; i < 4; ++i) {
        value += PortalNoise(p) * amplitude;
        p = p * 2.03 + vec2(7.1, 3.7);
        amplitude *= 0.5;
    }
    return value;
}

vec2 PortalApertureUv(vec2 uv, float aspect) {
    vec2 portalUv = uv * 2.0 - 1.0;
    portalUv.y -= 0.16;
    portalUv.x *= max(aspect, 0.0001);
    return portalUv;
}

struct PortalAperture {
    float radius;
    float fadeStart;
    float outerRadius;
    float coverage;
};

PortalAperture SamplePortalAperture(vec2 portalUv, float time, float phase) {
    float radius = length(portalUv);
    float angle = atan(portalUv.y, portalUv.x);
    float edgeNoise = PortalFbm(vec2(angle * 2.0 + phase + time * 0.32, radius * 7.0 - time * 0.24));
    float fineNoise = PortalFbm(portalUv * 11.0 + vec2(time * 0.48 + phase, -time * 0.36));
    float outerRadius = portalRadius + (edgeNoise - 0.5) * 0.10 + sin(angle * 14.0 + time * 1.3 + phase) * 0.012;
    float fadeStart = outerRadius - 0.12;
    float edgeFade = 1.0 - smoothstep(fadeStart, outerRadius, radius);
    float edgeDissolve = smoothstep(0.32, 0.80, fineNoise);
    float coverage = radius < fadeStart ? 1.0 : edgeFade * edgeDissolve;
    return PortalAperture(radius, fadeStart, outerRadius, coverage);
}
