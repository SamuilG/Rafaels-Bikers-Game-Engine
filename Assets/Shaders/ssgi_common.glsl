#ifndef SSGI_SET
#define SSGI_SET 0
#endif
layout(set = SSGI_SET, binding = 0) uniform sampler2D ssgiDepth;
layout(set = SSGI_SET, binding = 1) uniform sampler2D ssgiNormal;
layout(set = SSGI_SET, binding = 2) uniform sampler2D ssgiBright;

layout(push_constant) uniform SsgiParameters {
    mat4 projection;
    vec4 viewAxes[3];
    float radius;
    float strength;
    uint frame; // Composite reuses this as the debug selector.
    // Bits 0–4: history, backdrop, indirect only, visibility slices, adaptive steps.
    // Bits 8–15: count, 16–23: steps or sun shadow, 24–29: thickness or RC view.
    // Bit 30 selects RTGI (then bit 29 selects native resolution), 31: sky.
    uint flags;
} ssgi;

const uint ssgiHistoryValid = 1u;
const uint ssgiVisibilitySlices = 8u;
const uint ssgiAdaptiveSteps = 16u;
const uint ssgiRadianceCascades = 32u;
bool usesRc() { return (ssgi.flags & ssgiRadianceCascades) != 0u; }
bool usesRtgi() { return (ssgi.flags & 0x40000000u) != 0u; }
bool screenSky() { return (ssgi.flags & 0x80000000u) != 0u; }
// RTGI-only: 17 guided, 18 skins, 19 skin surfaces, 20 importance
// sampling, 21..23 diagnosis. SSGI reuses the same bits for step count.
bool rtgiGuided() { return (ssgi.flags & 0x40020000u) == 0x40020000u; }
uint rtgiDebug() { return rtgiGuided() ? ((ssgi.flags >> 21u) & 7u) : 0u; }
float rtgiLuma(vec3 value) { return dot(value, vec3(0.2126, 0.7152, 0.0722)); }
float rtgiVariance(vec2 moments) { return max(0.0, moments.y - moments.x * moments.x); }
// Relative standard error of the gathered signal. A small floor avoids
// spending the entire budget on near-black samples. Alpha is Bernoulli
// visibility and needs its own variance, even on a black surface.
float rtgiError(vec3 moments, float visibility) {
    float lum = rtgiVariance(moments.xy) / pow(0.03 + moments.x, 2.0);
    float sky = screenSky() ? 4.0 * visibility * (1.0 - visibility) : 0.0;
    return sqrt(max(lum, sky) / (max(moments.z, 1.0) * 5.0));
}
bool rtgiNative() { return (ssgi.flags & 0x60000000u) == 0x60000000u; }
bool usesSlices() { return (ssgi.flags & ssgiVisibilitySlices) != 0u; }
int sampleCount() { return int((ssgi.flags >> 8u) & 0xffu); }

// Some render targets truncate on write. A small one-sided error compounds
// over a long history, especially on dim walls. Explicitly round the bounded,
// nonnegative signal and its moments to the nearest representable half.
vec4 rtgiHistoryFP16(vec4 v) {
    uvec4 bits = floatBitsToUint(v);
    uvec4 rounded = (bits + 4095u + ((bits >> 13u) & 1u)) & 0xffffe000u;
    // The spacing below the smallest normal half is constant (2^-24).
    vec4 subnormal = roundEven(v * 16777216.0) * (1.0 / 16777216.0);
    return mix(subnormal, uintBitsToFloat(rounded), greaterThanEqual(v, vec4(1.0 / 16384.0)));
}

// A very bright sample with no comparable neighbour is unreliable when a
// receiver has just appeared. Bound only the excess over the local estimate.
// Once history contributes enough samples the entire Monte Carlo tail passes.
float rtgiIsolatedHit(float peak, float total) {
    return smoothstep(0.60, 0.96, peak / (total + 0.001)) * smoothstep(0.03, 0.17, peak);
}

float rtgiImpulseScale(float isolation, float current, float previous, float history) {
    float strength = smoothstep(0.0, 0.6, ssgi.viewAxes[1].w);
    if (rtgiGuided()) strength *= ssgi.viewAxes[1].x;
    // At 1 spp, pass at most 36% of an isolated excess into the new
    // estimate. History or multiple independent samples relax this bound.
    float share = min(1.0, 0.36 * sqrt(float(sampleCount())) / max(0.001, 1.0 - history));
    float excess = max(0.0, 1.0 - (0.01 + 2.0 * previous) / max(current, 0.0001));
    return 1.0 - strength * isolation * excess * (1.0 - share);
}

bool adaptiveSampling() { return (ssgi.flags & ssgiAdaptiveSteps) != 0u; }
int rcDebugView() { return usesRc() ? int((ssgi.flags >> 24) & 127u) : 0; }
int rcSpacing(int level) { return ((ssgi.flags & 64u) != 0u ? 8 : 4) << level; }

// The adaptive trace normally owns the history alpha channel. With sky
// enabled, keep its five confidence levels in disjoint ranges [0,1]..[8,9].
// Decode before interpolation so angular coverage never mixes with confidence.
float historyTrust(float a) {
    // RTGI stores only the first eleven ages. Mature histories keep the
    // entire [0,1] range of FP16 for visibility to avoid rounding drift.
    if (usesRtgi()) return a < 2.0 ? 12.0 : floor(a * 0.5);
    return screenSky() ? floor(a * 0.5) * 0.25 : a;
}
vec4 historyLight(vec4 value) {
    if (usesRtgi() || (screenSky() && adaptiveSampling())) value.a = mod(value.a, 2.0);
    return value;
}

ivec2 ssgiSize() { return textureSize(ssgiDepth, 0); }
ivec2 ssgiFullPixel(ivec2 halfPixel) { return rtgiNative() ? halfPixel : min(halfPixel * 2 + 1, ssgiSize() - 1); }
vec2 ssgiUv(ivec2 pixel) { return (vec2(pixel) + 0.5) / vec2(ssgiSize()); }

// Map full-resolution pixel indices to the centers selected by ssgiFullPixel.
// On odd axes the last two samples are one pixel apart instead of two.
vec2 ssgiHalfGrid(vec2 pixel) {
    vec2 extent = vec2(ssgiSize() - 1);
    if (rtgiNative()) return clamp(pixel, vec2(0.0), extent);
    vec2 last = floor(extent * 0.5);
    return clamp(max((pixel - 1.0) * 0.5, last + (pixel - extent)), vec2(0.0), last);
}

float linearDepth(float depth) {
    mat4 p = ssgi.projection;
    return abs((p[3][2] - depth * p[3][3]) / (depth * p[2][3] - p[2][2]));
}

vec4 surfaceGuide(ivec2 pixel) {
    float depth = texelFetch(ssgiDepth, pixel, 0).r;
    vec3 normal = texelFetch(ssgiNormal, pixel, 0).xyz;
    if (depth >= 1.0 || dot(normal, normal) < 0.25 || texelFetch(ssgiBright, pixel, 0).a > 1.5)
        return vec4(0.0);
    return vec4(normalize(normal), min(linearDepth(depth), 65504.0));
}

float guideWeight(vec4 center, vec4 neighbor) {
    if (center.w <= 0.0 || neighbor.w <= 0.0) return 0.0;
    float difference = abs(center.w - neighbor.w);
    float depthLimit = max(0.035, center.w * 0.04);
    return (1.0 - smoothstep(0.0, depthLimit, difference)) *
        smoothstep(0.75, 0.98, dot(center.xyz, neighbor.xyz));
}

// Both the initial temporal gather and the final RTGI filter must reject
// the same surfaces. Otherwise the second blend can reintroduce a disocclusion.
bool acceptsGiHistory(vec4 old, vec3 normal, float depth) {
    return old.w > 0.0 && dot(normal, old.xyz) >= (usesRtgi() ? 0.76 : 0.85) &&
        abs(depth - old.w) <= max(0.035, depth * 0.025);
}

bool reprojectGuide(sampler2D historyGuide, ivec2 pixel, vec4 guide, vec4 motion,
    float normalThreshold, float relativeDepthThreshold, out ivec2 previous) {
    vec2 previousUv = ssgiUv(pixel) + motion.xy;
    if (!(motion.w >= 0.5 && motion.z > 0.0) ||
        !all(greaterThanEqual(previousUv, vec2(0.0))) || !all(lessThan(previousUv, vec2(1.0)))) return false;
    previous = ivec2(ssgiHalfGrid(vec2(pixel) + motion.xy * vec2(ssgiSize())) + 0.5);
    vec4 oldGuide = texelFetch(historyGuide, previous, 0);
    return oldGuide.w > 0.0 && dot(guide.xyz, oldGuide.xyz) >= normalThreshold &&
        abs(motion.z - oldGuide.w) <= max(0.035, motion.z * relativeDepthThreshold);
}

float motionPixelsSquared(vec4 motion) {
    vec2 pixels = motion.xy * vec2(ssgiSize());
    return dot(pixels, pixels);
}

// Allow subpixel motion from TAA jitter on otherwise stable geometry.
const float ssgiStableSpeedSquared = 1.25 * 1.25;
