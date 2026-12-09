#version 450

layout(location = 0) in vec2 uv;
layout(location = 0) out float coverage;
layout(set = 1, binding = 0) uniform sampler2D sceneDepth;
layout(std140, set = 3, binding = 0) uniform SavedFrustum {
    mat4 clipFromWorld;
    vec4 depthMapping; // Saved depth = x + y / clip.w. zw removes saved raster jitter in NDC.
    vec4 originAndRange;
} saved;
layout(set = 3, binding = 1) uniform sampler2D savedDepth;

layout(push_constant) uniform RestrictedVision {
    mat4 worldFromClip; // Inverse unjittered current view-projection.
    vec4 viewerPosition;
    vec4 currentJitter; // zw is the current raster jitter in UV units.
    vec4 currentDepthMapping; // Current depth = x + y / clip.w.
    vec4 unused;
} pc;

const float SubsampleOffset = 0.375;
const float DepthRoundoff = 1.2e-7;

struct DepthPlane {
    float depth;
    vec2 slope; // Depth difference per texel.
    ivec2 side; // Zero is centered, otherwise the direction of the accepted one-sided slope.
};

struct ReprojectedHit {
    vec4 clip;
    vec4 stepX;
    vec4 stepY;
};

bool validDepth(float depth) {
    return depth >= 0.0 && depth < 1.0;
}

float depthAt(sampler2D source, ivec2 pixel, ivec2 extent) {
    if (any(lessThan(pixel, ivec2(0))) || any(greaterThanEqual(pixel, extent))) return 1.0;
    return texelFetch(source, pixel, 0).r;
}

bool depthSlope(float negative, float anchor, float positive, float maxOneSidedStep, float curvatureTolerance,
    out float slope, out int side) {
    bool hasNegative = validDepth(negative);
    bool hasPositive = validDepth(positive);
    if (!hasNegative && !hasPositive) return false;

    float backward = anchor - negative;
    float forward = positive - anchor;
    if (hasNegative && hasPositive) {
        float longStep = max(abs(backward), abs(forward));
        float shortStep = min(abs(backward), abs(forward));
        bool comparableSteps = shortStep >= 0.25 * longStep && longStep <= maxOneSidedStep;
        float slopeTolerance = 2e-7 + 0.12 * longStep;
        if (comparableSteps) slopeTolerance += curvatureTolerance;
        if (abs(forward - backward) <= slopeTolerance) {
            slope = 0.5 * (forward + backward);
            side = 0;
            return true;
        }
        if (shortStep > 0.35 * longStep) return false;
    }
    side = hasPositive && (!hasNegative || abs(forward) < abs(backward)) ? 1 : -1;
    slope = side > 0 ? forward : backward;
    return abs(slope) <= maxOneSidedStep;
}

bool fitDepthPlane(sampler2D source, ivec2 pixel, ivec2 extent, float depth, vec2 depthMapping, out DepthPlane plane) {
    if (!validDepth(depth)) return false;
    float depthToInfinity = abs(depthMapping.x - depth);
    float depthPerMeter = depthToInfinity * depthToInfinity / max(abs(depthMapping.y), 1e-6);
    float curvatureTolerance = 0.04 * depthPerMeter;
    float maxOneSidedStep = 0.025 * depthToInfinity + 2e-7;
    plane.depth = depth;
    return depthSlope(depthAt(source, pixel - ivec2(1, 0), extent), depth,
            depthAt(source, pixel + ivec2(1, 0), extent), maxOneSidedStep, curvatureTolerance, plane.slope.x, plane.side.x)
        && depthSlope(depthAt(source, pixel - ivec2(0, 1), extent), depth,
            depthAt(source, pixel + ivec2(0, 1), extent), maxOneSidedStep, curvatureTolerance, plane.slope.y, plane.side.y);
}

bool supportsOffset(ivec2 side, vec2 offset, float extension) {
    return all(greaterThanEqual(vec2(side) * offset, vec2(-extension)));
}

bool reprojectCurrentHit(out ReprojectedHit hit) {
    ivec2 extent = textureSize(sceneDepth, 0);
    vec2 rasterUv = uv + pc.currentJitter.zw;
    vec2 rasterTexel = rasterUv * vec2(extent) - 0.5;
    ivec2 pixel = clamp(ivec2(floor(rasterTexel + 0.5)), ivec2(0), extent - 1);
    float depth = texelFetch(sceneDepth, pixel, 0).r;
    if (!validDepth(depth)) return false;
    vec2 offset = rasterTexel - vec2(pixel);
    DepthPlane current;
    bool recenter = fitDepthPlane(sceneDepth, pixel, extent, depth, pc.currentDepthMapping.xy, current)
        && supportsOffset(current.side, offset, 1e-4);
    vec2 stableUv = uv;
    if (recenter) {
        depth += dot(current.slope, offset);
        if (!validDepth(depth)) return false;
    } else {
        // Across a depth edge, project the actual hit instead of extrapolating into its neighbor.
        stableUv = (vec2(pixel) + 0.5) / vec2(extent) - pc.currentJitter.zw;
    }

    vec4 world = pc.worldFromClip * vec4(stableUv * 2.0 - 1.0, depth, 1.0);
    if (abs(world.w) <= 1e-6) return false;
    vec3 position = world.xyz / world.w;
    vec3 relative = position - saved.originAndRange.xyz;
    if (dot(relative, relative) > saved.originAndRange.w * saved.originAndRange.w) return false;

    hit.clip = saved.clipFromWorld * vec4(position, 1.0);
    if (!(hit.clip.w > 0.0 && hit.clip.z >= 0.0 && hit.clip.z <= hit.clip.w)) return false;
    vec2 leftScanNdc = hit.clip.xy / hit.clip.w + saved.depthMapping.zw;
    if (any(greaterThan(abs(leftScanNdc), vec2(1.0)))) return false;

    hit.stepX = vec4(0.0);
    hit.stepY = vec4(0.0);
    if (recenter) {
        hit.stepX = saved.clipFromWorld * pc.worldFromClip[0] * (2.0 / (float(extent.x) * world.w));
        hit.stepY = saved.clipFromWorld * pc.worldFromClip[1] * (2.0 / (float(extent.y) * world.w));
    }
    return true;
}

float planeSide(vec4 clip, float depth, vec2 gradient, vec2 anchorNdc) {
    return clip.z - depth * clip.w - dot(gradient, clip.xy - anchorNdc * clip.w);
}

bool matchesSavedPlane(DepthPlane plane, ivec2 pixel, ivec2 extent, vec2 texel, ReprojectedHit hit,
    ivec2 nearestPixel, float nearestDepth) {
    if (!supportsOffset(plane.side, texel - vec2(pixel), 0.5)) return false;
    vec2 anchorNdc = (vec2(pixel) + 0.5) / vec2(extent) * 2.0 - 1.0;
    vec2 gradient = plane.slope * 0.5 * vec2(extent);
    const float viewDepthTolerance = 0.015;
    float depthTolerance = DepthRoundoff
        + abs(saved.depthMapping.y) * viewDepthTolerance / (hit.clip.w * (hit.clip.w + viewDepthTolerance));
    // A resolved sample may come from another location within its pixel.
    // Project that uncertainty onto this validated depth plane.
    float savedBudget = SubsampleOffset * dot(abs(plane.slope), vec2(1.0));
    float currentBudget = SubsampleOffset * (abs(planeSide(hit.stepX, plane.depth, gradient, anchorNdc))
        + abs(planeSide(hit.stepY, plane.depth, gradient, anchorNdc))) / hit.clip.w;
    float error = abs(planeSide(hit.clip, plane.depth, gradient, anchorNdc)) / hit.clip.w;
    if (error > depthTolerance + savedBudget + currentBudget) return false;

    // At a depth edge, interpolation cannot reveal a farther surface behind
    // a clearly closer hit on the center ray.
    float referenceAtNearest = plane.depth + dot(plane.slope, vec2(nearestPixel - pixel));
    if (nearestDepth + depthTolerance + savedBudget < referenceAtNearest) return false;

    vec4 eye = saved.clipFromWorld * vec4(pc.viewerPosition.xyz, 1.0);
    vec2 eyeOffset = eye.xy - anchorNdc * eye.w;
    float roundoff = 2e-7 * (abs(eye.z) + abs(plane.depth * eye.w) + dot(abs(gradient), abs(eyeOffset)))
        + 1e-4 * abs(saved.depthMapping.y);
    return planeSide(eye, plane.depth, gradient, anchorNdc) < -roundoff;
}

void main() {
    ReprojectedHit hit;
    if (!reprojectCurrentHit(hit)) discard;
    ivec2 extent = textureSize(savedDepth, 0);
    vec2 texel = (hit.clip.xy / hit.clip.w * 0.5 + 0.5) * vec2(extent) - 0.5;
    ivec2 nearestPixel = clamp(ivec2(floor(texel + 0.5)), ivec2(0), extent - 1);
    float nearestDepth = depthAt(savedDepth, nearestPixel, extent);
    const ivec2 corners[4] = ivec2[](ivec2(0), ivec2(1, 0), ivec2(0, 1), ivec2(1));
    ivec2 base = ivec2(floor(texel));
    vec2 blend = fract(texel);
    vec4 weights = vec4((1.0 - blend.x) * (1.0 - blend.y), blend.x * (1.0 - blend.y),
        (1.0 - blend.x) * blend.y, blend.x * blend.y);
    vec4 depths;
    for (int i = 0; i < 4; ++i) depths[i] = depthAt(savedDepth, base + corners[i], extent);

    DepthPlane nearestPlane;
    bool nearestFit = fitDepthPlane(savedDepth, nearestPixel, extent, nearestDepth, saved.depthMapping.xy, nearestPlane);
    bool nearestMatches = nearestFit && matchesSavedPlane(nearestPlane, nearestPixel, extent, texel, hit, nearestPixel, nearestDepth);
    if (nearestFit && all(equal(nearestPlane.side, ivec2(0)))) {
        // A single fit covers a broad wall when all four samples lie on it.
        float tolerance = DepthRoundoff + 0.12 * dot(abs(nearestPlane.slope), vec2(1.0));
        bool samePlane = true;
        for (int i = 0; i < 4; ++i) {
            float reference = nearestDepth + dot(nearestPlane.slope, vec2(base + corners[i] - nearestPixel));
            samePlane = samePlane && validDepth(depths[i]) && abs(depths[i] - reference) <= tolerance;
        }
        if (samePlane) {
            if (!nearestMatches) discard;
            coverage = 1.0;
            return;
        }
    }

    // Filter binary visibility, never filter between depths at a discontinuity.
    coverage = 0.0;
    for (int i = 0; i < 4; ++i) {
        if (weights[i] <= 1e-4) continue;
        ivec2 pixel = base + corners[i];
        bool match = nearestMatches;
        if (any(notEqual(pixel, nearestPixel))) {
            DepthPlane plane;
            match = fitDepthPlane(savedDepth, pixel, extent, depths[i], saved.depthMapping.xy, plane)
                && matchesSavedPlane(plane, pixel, extent, texel, hit, nearestPixel, nearestDepth);
        }
        if (match) coverage += weights[i];
    }
    if (coverage <= 0.0) discard;
}
