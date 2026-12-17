#version 450
#extension GL_GOOGLE_include_directive : require
#include "ssgi_common.glsl"

layout(set = 0, binding = 3) uniform sampler2D radianceSource;
layout(set = 0, binding = 5) uniform sampler2D motionVectors;
layout(set = 0, binding = 6) uniform sampler2D previousSignal;
layout(set = 0, binding = 7) uniform sampler2D historyGuide;
layout(location = 0) out vec4 indirect;

const int nearSteps = 12;
const float nearRange = 12.0;
const float pi = 3.14159265359;
const float tau = 2.0 * pi;

float noise(uvec3 v) {
    uint x = v.x * 73856093u ^ v.y * 19349663u ^ v.z * 83492791u;
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    return float((x ^ (x >> 16)) >> 8) / 16777216.0;
}

vec4 traceRay(vec3 origin, vec3 direction, mat3 viewRotation, ivec2 receiver,
    float jitter, float nearRadius, int farSteps) {
    vec4 base = ssgi.projection * vec4(origin, 1.0);
    vec4 slope = ssgi.projection * vec4(direction, 0.0);
    float previousDistance = 0.0;
    float thickness = clamp(ssgi.radius * 0.035, 0.025, 0.18);
    for (int stepIndex = 0; stepIndex < nearSteps + farSteps; ++stepIndex) {
        float offset = 0.5 + 0.5 * jitter;
        float distance;
        if (stepIndex < nearSteps) {
            float fraction = (float(stepIndex) + offset) / float(nearSteps);
            distance = max(0.015, nearRadius * fraction * fraction);
        } else {
            float fraction = (float(stepIndex - nearSteps) + offset) / float(farSteps);
            distance = mix(nearRadius, ssgi.radius, fraction);
        }
        // Depth is monotone along a projected ray. Compare in device space
        // until the first crossing and linearize only the refined hit.
        vec4 clip = base + slope * distance;
        if (clip.w <= 0.0 || clip.z < 0.0 || clip.z > clip.w) break;
        vec2 uv = 0.5 + 0.5 * clip.xy / clip.w;
        if (any(lessThan(uv, vec2(0))) || any(greaterThanEqual(uv, vec2(1)))) break;
        ivec2 pixel = ivec2(uv * vec2(ssgiSize()));
        float depth = texelFetch(ssgiDepth, pixel, 0).r;
        if (clip.z > depth * clip.w && any(notEqual(pixel, receiver))) {
            float nearHit = previousDistance;
            float farHit = distance;
            for (int iteration = 0; iteration < 4; ++iteration) {
                float middle = (nearHit + farHit) * 0.5;
                vec4 mid = base + slope * middle;
                vec2 testUv = 0.5 + 0.5 * mid.xy / mid.w;
                ivec2 testPixel = clamp(ivec2(testUv * vec2(ssgiSize())), ivec2(0), ssgiSize() - 1);
                float testDepth = texelFetch(ssgiDepth, testPixel, 0).r;
                if (mid.z > testDepth * mid.w && any(notEqual(testPixel, receiver))) {
                    farHit = middle;
                    depth = testDepth;
                    pixel = testPixel;
                    uv = testUv;
                } else nearHit = middle;
            }
            if (-(origin.z + direction.z * farHit) - linearDepth(depth) > thickness)
                return vec4(0.0);
            // A dark surface or a back face can block the sky without
            // contributing diffuse radiance. Fade uncertain boundary hits.
            float edge = min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y));
            float support = smoothstep(0.0, 0.075, edge) *
                (1.0 - smoothstep(ssgi.radius * 0.65, ssgi.radius, farHit));
            vec3 hitNormal = texelFetch(ssgiNormal, pixel, 0).xyz;
            if (texelFetch(ssgiBright, pixel, 0).a > 1.5 || dot(hitNormal, hitNormal) < 0.25)
                return vec4(0.0, 0.0, 0.0, screenSky() ? support : 0.0);
            float facing = dot(viewRotation * normalize(hitNormal), -direction);
            float confidence = smoothstep(0.03, 0.2, facing) * support;
            vec3 source = texelFetch(radianceSource, pixel, 0).rgb;
            return vec4(source * confidence, screenSky() ? support : confidence);
        }
        previousDistance = distance;
    }
    return vec4(0.0);
}

// Estimate the angular coverage of visible depth samples in screen-space slices.
// A finite depth slab occupies sectors so farther samples cannot light them twice.
uint sliceCoverage(float front, float back) {
    int first = clamp(int(front * (32.0 / pi)), 0, 31);
    // Round up thin spans, so a visible surface can claim at least one sector.
    int end = min(32, first + int(ceil((back - front) * (32.0 / pi))));
    uint belowFirst = (1u << first) - 1u;
    uint belowEnd = end == 32 ? 0xffffffffu : (1u << end) - 1u;
    return belowEnd & ~belowFirst;
}

int traceBudget(ivec2 halfPixel, ivec2 pixel, vec4 guide, float depthSlope, int limit) {
    if (!adaptiveSampling() || (ssgi.flags & ssgiHistoryValid) == 0u) return limit;
    // Refresh at full detail on a staggered tile schedule even if the previous
    // signal converged. A missed thin emitter must not keep itself low budget.
    ivec2 tile = halfPixel / 8;
    if (((ssgi.frame + uint(tile.x * 3 + tile.y)) & 7u) == 0u) return limit;
    float depthGap = max(0.045, guide.w * 0.025);
    if (depthSlope > depthGap) return limit;

    ivec2 previous;
    vec4 motion = texelFetch(motionVectors, pixel, 0);
    if (motionPixelsSquared(motion) > ssgiStableSpeedSquared ||
        !reprojectGuide(historyGuide, pixel, guide, motion, 0.94, 0.015, previous) ||
        historyTrust(texelFetch(previousSignal, previous, 0).a) < 0.75) return limit;

    // Derivatives cover the surrounding quad. Also test the direct neighbors
    // so the narrow edge of a surface can be seen on either side of that quad.
    vec2 texel = 1.0 / vec2(ssgiSize());
    vec4 forward = textureGather(ssgiDepth, (vec2(pixel) + 1.0) * texel, 0);
    vec4 backward = textureGather(ssgiDepth, vec2(pixel) * texel, 0);
    vec4 lo = min(forward, backward), hi = max(forward, backward);
    float nearest = min(min(lo.x, lo.y), min(lo.z, lo.w));
    float farthest = max(max(hi.x, hi.y), max(hi.z, hi.w));
    if (farthest >= 1.0 || linearDepth(farthest) - linearDepth(nearest) > depthGap) return limit;

    return max(4, (limit * 2 + 2) / 3);
}

vec4 gatherSliceSide(vec3 position, vec3 normal, vec3 toEye, vec3 tangent,
    vec2 centerUv, vec2 stepUv, float maxPixels, mat4 inverseProjection, mat3 viewRotation,
    float stepJitter, int steps, int fullSteps, float thickness) {
    // Keep the sample budget inside the visible depth buffer.
    vec2 edgeDistance = mix(centerUv, 1.0 - centerUv, greaterThan(stepUv, vec2(0.0)));
    vec2 edgePixels = edgeDistance / max(abs(stepUv), vec2(1e-7));
    float extent = min(maxPixels, min(edgePixels.x, edgePixels.y));
    if (extent <= 1.5) return vec4(0.0);

    uint occupied = 0u;
    vec4 incident = vec4(0.0);
    ivec2 previousPixel = ivec2(centerUv * vec2(ssgiSize()));
    // Preserve the full-budget samples nearest the receiver, where a missed
    // surface most visibly changes contact lighting and fills visibility bins.
    const float nearTaps = 2.0;
    float farStrideDelta = float(fullSteps - steps) / (float(steps) - nearTaps);
    for (int i = 0; i < steps; ++i) {
        float tap = float(i) + stepJitter;
        float fraction = (tap + max(0.0, tap - nearTaps) * farStrideDelta) / float(fullSteps);
        vec2 sampleUv = centerUv + stepUv * mix(1.5, extent, fraction * fraction);
        ivec2 pixel = clamp(ivec2(sampleUv * vec2(ssgiSize())), ivec2(0), ssgiSize() - 1);
        if (all(equal(pixel, previousPixel))) continue;
        previousPixel = pixel;

        float depth = texelFetch(ssgiDepth, pixel, 0).r;
        if (depth >= 1.0) continue;
        sampleUv = ssgiUv(pixel);
        vec4 samplePosition = inverseProjection * vec4(sampleUv * 2.0 - 1.0, depth, 1.0);
        vec3 delta = samplePosition.xyz / samplePosition.w - position;
        float distance2 = dot(delta, delta);
        if (distance2 < 0.025 * 0.025 || distance2 >= ssgi.radius * ssgi.radius) continue;

        float across = dot(delta, tangent);
        if (across <= 1e-5) continue;
        float frontDepth = dot(delta, toEye);
        uint sampleSectors = sliceCoverage(atan(across, frontDepth),
            atan(across, frontDepth - thickness));
        uint visible = sampleSectors & ~occupied;
        occupied |= sampleSectors;
        if (visible == 0u) continue;

        float distance = sqrt(distance2);
        vec3 direction = delta / distance;
        float receiving = dot(normal, direction);
        if (receiving <= 0.0) continue;
        float edge = min(min(sampleUv.x, sampleUv.y), min(1.0 - sampleUv.x, 1.0 - sampleUv.y));
        // The slice azimuth integral divided by pi leaves a polar bin width of
        // pi/32. across/distance is sin(theta), the solid angle Jacobian.
        float blocked = float(bitCount(visible)) * (pi / 32.0) * (across / distance) * receiving *
            smoothstep(0.0, 0.05, edge) * (1.0 - smoothstep(ssgi.radius * 0.75, ssgi.radius, distance));
        if (screenSky()) incident.a += blocked;
        // Portals occupy sectors like opaque geometry but never emit into GI.
        if (texelFetch(ssgiBright, pixel, 0).a > 1.5) continue;
        vec3 sourceNormal = texelFetch(ssgiNormal, pixel, 0).xyz;
        if (dot(sourceNormal, sourceNormal) < 0.25) continue;
        float emitting = dot(normalize(viewRotation * sourceNormal), -direction);
        if (emitting <= 0.0) continue;
        float weight = blocked * smoothstep(0.03, 0.2, emitting);
        incident.rgb += texelFetch(radianceSource, pixel, 0).rgb * weight;
        if (!screenSky()) incident.a += weight;
    }
    return incident;
}

vec4 gatherSlices(vec3 position, vec3 normal, vec2 centerUv, mat4 inverseProjection,
    mat3 viewRotation, float rotationAngle, float stepJitter, int slices,
    int steps, int fullSteps, float thickness) {
    bool perspective = ssgi.projection[2][3] != 0.0;
    vec3 toEye = perspective ? normalize(-position) : vec3(0.0, 0.0, 1.0);
    vec2 texelSize = 1.0 / vec2(ssgiSize());
    float maxPixels = ssgi.radius * abs(ssgi.projection[1][1]) /
        (texelSize.y * 2.0 * (perspective ? max(-position.z, 0.001) : 1.0));
    vec4 incident = vec4(0.0);
    for (int i = 0; i < slices; ++i) {
        float angle = rotationAngle + pi * float(i) / float(slices);
        vec2 stepUv = vec2(cos(angle), sin(angle)) * texelSize;
        vec3 axis = (inverseProjection * vec4(2.0 * stepUv, 0.0, 0.0)).xyz;
        vec3 tangent = normalize(axis - toEye * dot(axis, toEye));
        incident += gatherSliceSide(position, normal, toEye, tangent, centerUv, stepUv,
            maxPixels, inverseProjection, viewRotation, stepJitter, steps, fullSteps, thickness);
        incident += gatherSliceSide(position, normal, toEye, -tangent, centerUv, -stepUv,
            maxPixels, inverseProjection, viewRotation, stepJitter, steps, fullSteps, thickness);
    }
    incident /= float(slices);
    return clamp(incident, vec4(0.0), vec4(65504.0, 65504.0, 65504.0, 1.0));
}

void main() {
    indirect = vec4(0.0);
    ivec2 halfPixel = ivec2(gl_FragCoord.xy);
    ivec2 pixel = ssgiFullPixel(halfPixel);
    vec4 guide = surfaceGuide(pixel);
    // Evaluate derivatives uniformly before discarding uncovered/Portal lanes.
    float depthSlope = adaptiveSampling() ? fwidth(guide.w) : 0.0;
    if (guide.w <= 0.0) return;

    mat4 inverseProjection = inverse(ssgi.projection);
    vec2 uv = ssgiUv(pixel);
    vec4 position = inverseProjection *
        vec4(uv * 2.0 - 1.0, texelFetch(ssgiDepth, pixel, 0).r, 1.0);
    mat3 rotation = mat3(ssgi.viewAxes[0].xyz, ssgi.viewAxes[1].xyz, ssgi.viewAxes[2].xyz);
    vec3 normal = normalize(rotation * guide.xyz);
    // Locally stratify both hemispherical dimensions. Adjacent receivers
    // cover different portions of the hemisphere within the filter footprint.
    vec2 p = vec2(halfPixel & 255);
    // Dither the lattice within a stratum to break up diagonal bands. Use
    // different permutations for azimuth and elevation. The upper bits
    // offset successive eight-frame groups so a narrow emitter cannot
    // fall into the same gap on every refresh.
    vec2 scramble = vec2(noise(uvec3(halfPixel, 1)), noise(uvec3(halfPixel, 2)));
    vec2 phase = vec2(dot(p, vec2(0.75487767, 0.56984030)),
                      dot(p, vec2(0.43015970, 0.75487767))) + (scramble - 0.5) * 0.35;
    uint frame = ssgi.frame & 31u;
    vec2 sequence = fract(phase + vec2(frame * 13u, bitfieldReverse(frame) >> 27u) * (1.0 / 32.0));
    float xi = sequence.x;
    float rotationNoise = sequence.y;
    int directions = sampleCount();
    if (usesSlices()) {
        int fullSteps = max(4, int((ssgi.flags >> 16u) & 0xffu));
        int steps = traceBudget(halfPixel, pixel, guide, depthSlope, fullSteps);
        float thickness = float((ssgi.flags >> 24u) & 127u) * 0.1;
        indirect = gatherSlices(position.xyz / position.w, normal, uv, inverseProjection,
            rotation, pi * rotationNoise / float(directions), xi, directions, steps, fullSteps, thickness);
        return;
    }

    vec3 origin = position.xyz / position.w + normal * clamp(guide.w * 0.001, 0.015, 0.08);
    vec3 tangent = normalize(cross(abs(normal.z) < 0.99 ? vec3(0, 0, 1) : vec3(0, 1, 0), normal));
    mat3 basis = mat3(tangent, cross(normal, tangent), normal);
    float rotationAngle = tau * rotationNoise;
    int rayCount = traceBudget(halfPixel, pixel, guide, depthSlope, max(4, directions));
    // Keep near-surface depth sampling dense even at the largest radius.
    float nearRadius = min(ssgi.radius, nearRange);
    int farSteps = min(nearSteps, int(ceil((ssgi.radius - nearRadius) * 0.6)));
    for (int ray = 0; ray < rayCount; ++ray) {
        // Cosine-weighted hemisphere: averaging Li estimates irradiance / pi.
        float r2 = (float(ray) + xi) / float(rayCount);
        float angle = rotationAngle + float(ray) * 2.39996323;
        vec3 direction = basis * vec3(sqrt(r2) * vec2(cos(angle), sin(angle)), sqrt(1.0 - r2));
        float stepJitter = fract(xi + float(ray) * 0.61803399);
        indirect += traceRay(origin, direction, rotation, pixel, stepJitter, nearRadius, farSteps) / float(rayCount);
    }
}
