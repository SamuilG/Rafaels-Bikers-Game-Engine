#ifndef STEER_ATMOSPHERE_GLSL
#define STEER_ATMOSPHERE_GLSL
#include "sky_clouds.glsl"

// Ground-level, spherical single scattering. Heights and optical columns are
// in kilometres. Use the same spectral extinction for camera and solar rays.
const float skyRadius = 6360.0;
const vec2 skyScaleHeight = vec2(8.0, 1.2);
const vec3 skyRayleigh = vec3(0.005802, 0.013558, 0.033100);
const vec3 skyOzone = vec3(0.000650, 0.001881, 0.000085);

vec3 skyOpticalDepth(vec3 column, vec3 strength) {
    vec3 amount = column * strength;
    return skyRayleigh * amount.x + 0.00444 * amount.y + skyOzone * amount.z;
}

// Approximate the optical path up an exponential profile by interpolating
// between a vertical scale height and the grazing column sqrt(pi*R*H/2).
// For descending rays, reflect the integral around the tangent point.
vec3 solarTransmission(float h, float mu, vec3 strength) {
    float r = skyRadius + h;
    float sin2 = max(1.0 - mu * mu, 0.0);
    vec2 column = exp(-h / skyScaleHeight) * 2.0 * skyScaleHeight /
        (abs(mu) + sqrt(mu * mu + 2.5464791 * skyScaleHeight / r * sin2));
    float terminator = 1.0;
    if (mu < 0.0) {
        float tangent = h - r * mu * mu / (1.0 + sqrt(sin2));
        if (tangent < -0.5) return vec3(0.0);
        terminator = smoothstep(-0.5, 0.5, tangent);
        column = sqrt(6.2831853 * r * skyScaleHeight) * exp(-max(tangent, 0.0) / skyScaleHeight) - column;
    }
    // Exact path length within a uniform ozone shell, including the opposite
    // side of a grazing path when the sun has dipped below the local horizon.
    float t = -r * mu;
    vec2 delta = vec2(17.5, 32.5) - h;
    vec2 halfChord = sqrt(max(t * t + delta * (2.0 * r + delta), vec2(0.0)));
    vec2 segments = max(t + halfChord, vec2(0.0)) - max(t - halfChord, vec2(0.0));
    return terminator * exp(-skyOpticalDepth(vec3(column, segments.y - segments.x), strength));
}

vec3 scatteredSky(AtmosphereData a, vec3 d, float cosTheta, float height) {
    float r = skyRadius + height;
    float b = r * d.y;
    float path = sqrt(b * b + (70.0 - height) * (skyRadius + 70.0 + r)) - b;
    float phaseR = 0.0596831 * (1.0 + cosTheta * cosTheta);
    const float g = 0.82;
    float shape = 1.0 + g * g - 2.0 * g * cosTheta;
    float phaseM = 0.07957747 * (1.0 - g * g) / (shape * sqrt(shape));
    vec3 betaR = phaseR * skyRayleigh * a.scattering.x;
    float betaM = phaseM * 0.003996 * a.scattering.y;
    vec2 column = vec2(0.0);
    vec3 sum = vec3(0.0);
    // The shell's analytic overlap avoids bands when an integration
    // midpoint crosses either edge of the ozone layer.
    vec2 z = vec2(17.5, 32.5) - height;
    vec2 entry = sqrt(b * b + z * (2.0 * r + z)) - b;
    // Quadratic spacing resolves the dense air near the observer. No nested
    // solar march is needed, even at sunrise or on the horizon.
    const int steps = 10;
    float start = 0.0;
    for (int i = 1; i <= steps; ++i) {
        float u = float(i) / float(steps);
        float end = path * u * u;
        float m = (end + start) * 0.5;
        float altitude = sqrt(r * r + m * (m + 2.0 * b)) - skyRadius;
        float mu = (a.sun.y * r + cosTheta * m) / (skyRadius + altitude);
        vec2 amount = exp(-altitude / skyScaleHeight) * (end - start);
        start = end;
        float ozone = clamp(m - entry.x, 0.0, entry.y - entry.x);
        vec3 tau = skyOpticalDepth(vec3(column + 0.5 * amount, ozone), a.scattering.xyz);
        vec3 tr = solarTransmission(altitude, mu, a.scattering.xyz) * exp(-tau);
        sum += tr * (betaR * amount.x + betaM * amount.y);
        column += amount;
    }
    return sum * (5.5 * a.scattering.w);
}

// Hash points in direction space, avoiding polar compression and meridian
// seams. Only the visible background contains the subpixel celestial sources.
float skyStars(vec3 d, float pixelAngle) {
    vec3 p = d * 270.0;
    vec3 key = fract(floor(p) * vec3(0.1031, 0.11369, 0.13787));
    key += dot(key, key.yxz + 19.19);
    vec3 q = fract((key.xxy + key.yxx) * key.zyx);
    float flux = smoothstep(0.955, 1.0, q.y);
    vec3 delta = fract(p) - (0.2 + 0.6 * q);
    float sigma2 = 0.004 + 0.045 * pow(270.0 * pixelAngle, 2.0);
    return flux * flux * 0.003 / sigma2 * exp(-dot(delta, delta) / sigma2);
}

// Evaluate the same two cloud intersections for both the visible disk and
// the camera lens. The shadow-strength slider only affects scene lighting.
struct CloudProfile {
    float depth;
    float body;
    float gradient;
};
CloudProfile cloudProfile(AtmosphereData a, vec3 eye, vec3 d) {
    if (a.clouds.x <= 0.0 || a.clouds.y <= 0.0 || d.y <= 0.0 || eye.y >= a.clouds.z)
        return CloudProfile(0.0, 0.0, 0.0);
    vec2 p = cloudFootprint(a, eye, d);
    float weather = cloudWeather(p);
    vec2 q = (cloudOctave * cloudOctave * cloudOctave) * p;
    float detail = 0.16 * (cloudNoise(q) - 0.5);
    for (int i = 1; i <= 3; ++i) {
        q = cloudOctave * q;
        detail += (cloudNoise(q) - 0.5) * (0.16 * exp2(-float(i)));
    }
    // Trace a broad upper lobe as well as the base. The two intersections
    // separate towards the horizon, giving the bank visible thickness.
    vec2 slope = d.xz / max(d.y, 0.18);
    float top = cloudWeather(p + 0.00008 * a.clouds.z * slope);
    float fine = smoothstep(0.06, 0.38, d.y);
    float body = weather + detail * (0.34 + 0.66 * fine);
    float depth = cloudDepth(a, max(body, top + 0.25 * detail - 0.095));
    return CloudProfile(depth, body, top - weather);
}

float celestialVisibility(float depth, float elevation) {
    return exp(-3.2 * depth / max(0.25, elevation));
}

vec3 skyCloudLayer(AtmosphereData a, vec3 eye, vec3 d, vec3 clearSky, vec3 celestial, float cosTheta, float night) {
    CloudProfile profile = cloudProfile(a, eye, d);
    float depth = profile.depth;
    if (depth <= 0.0) return clearSky + celestial;
    float optical = depth / max(0.25, d.y);
    vec3 lightDir = mix(a.sun.xyz, -a.sun.xyz, night);
    float forward = max(cosTheta * (1.0 - 2.0 * night), 0.0);
    float delta = profile.body - cloudWeather(cloudFootprint(a, eye, d) + 0.13 * lightDir.xz);
    float lit = clamp(0.40 - 3.5 * delta + 2.2 * profile.gradient, 0.0, 1.0);
    float edge = exp(-0.77 * depth);
    float scatter = 0.009 + 0.24 * lit * exp(-0.34 * depth) + edge * (0.06 + 0.70 * pow(forward, 10.0));
    vec3 sunlight = a.scattering.w * solarTransmission(0.001 * a.clouds.z + 0.8, a.sun.y, a.scattering.xyz);
    vec3 moonlight = vec3(0.009, 0.013, 0.021) * night;
    float daylight = smoothstep(-0.09, 0.16, a.sun.y);
    vec3 ambient = mix(vec3(0.0012, 0.0021, 0.004), vec3(0.038, 0.056, 0.085) * a.scattering.w, daylight);
    vec3 color = (0.45 + 0.45 * edge + 0.45 * lit) * ambient + (sunlight + moonlight) * scatter;
    float haze = smoothstep(0.0, 0.34, d.y);
    return mix(clearSky, color, (1.0 - exp(-optical)) * haze) + celestial * celestialVisibility(depth, d.y);
}

// Set pixelAngle to zero for lighting. The renderer already evaluates the
// directional sun in the BRDF, shadow maps and probe ray hits.
vec3 skyRadiance(AtmosphereData a, vec3 eye, vec3 direction, float pixelAngle, vec3 solarDisk) {
    float night = 1.0 - smoothstep(-0.16, 0.015, a.sun.y);
    float daylight = smoothstep(-0.08, 0.40, a.sun.y);
    vec3 ground = mix(vec3(0.00045, 0.00065, 0.0012), vec3(0.031, 0.034, 0.041) * a.scattering.w, daylight);
    if (direction.y <= -0.14) return ground;
    vec3 d = normalize(vec3(direction.x, max(direction.y, 0.0), direction.z));
    float c = clamp(dot(d, a.sun.xyz), -1.0, 1.0);
    float height = clamp(eye.y * 0.001, 0.0, 16.0);
    vec3 sky = a.sun.y < -0.22 ? vec3(0.0) : scatteredSky(a, d, c, height);
    float airglow = 1.0 - smoothstep(0.0, 0.45, d.y);
    sky += night * (vec3(0.00065, 0.0015, 0.0042) + airglow * vec3(0.0045, 0.0040, 0.0050)
                    + vec3(0.005, 0.011, 0.027) * exp(-13.0 * (1.0 + c)));
    vec3 celestial = solarDisk;
    if (pixelAngle > 0.0 && direction.y > 0.0) {
        float width = clamp(pixelAngle * 0.6, 0.0001, 0.002);
        if (night > 0.0) {
            float moon = 1.0 - smoothstep(0.006 - width, 0.006 + width, length(d + a.sun.xyz));
            celestial += night * smoothstep(0.0, 0.15, d.y) *
                (vec3(0.55, 0.64, 0.78) * moon + skyStars(d, pixelAngle));
        }
    }
    sky = skyCloudLayer(a, eye, d, sky, celestial, c, night);
    return mix(ground, sky, smoothstep(-0.14, 0.0, direction.y));
}
#endif
