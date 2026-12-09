#version 460
#extension GL_GOOGLE_include_directive : require
#include "scan_gaussian_common.glsl"

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 closureColor;
layout(location = 1) out float closureDistance;
layout(set = 0, binding = 0) uniform sampler2D fullAccumulation;
layout(set = 0, binding = 1) uniform sampler2D fullGuide;
layout(set = 0, binding = 3) uniform sampler2D halfGuide;
layout(set = 0, binding = 4) uniform sampler2D occluderDepth;
layout(set = 0, binding = 6) uniform sampler2D rasterDepth;
layout(set = 0, binding = 7) uniform sampler2D previousClosure;
layout(set = 0, binding = 8) uniform sampler2D previousDistance;
#include "scan_gaussian_raster.glsl"

struct SurfacePlane {
    float depth;
    vec2 slope;
};

// The guide stores one minus the center coverage. A center at a pixel corner
// needs to qualify in its nearest pixels, including after subpixel motion.
const float ScanSeedGuideLimit = 0.60;
const int LocalScanPitch = 6;

bool fitRasterPlane(ivec2 pixel, float depth, float distance, out SurfacePlane plane) {
    vec4 neighbors;
    float maximumStep = max(0.035, 0.08 * distance);
    for (int i = 0; i < 4; ++i) {
        neighbors[i] = texelFetch(rasterDepth, pixel + axialNeighbors[i], 0).r;
        float neighborDistance;
        if (!rasterViewDistance(neighbors[i], neighborDistance) || abs(neighborDistance - distance) > maximumStep)
            return false;
    }
    if (!planarDepthPair(depth, neighbors.xy) || !planarDepthPair(depth, neighbors.zw)) return false;
    plane = SurfacePlane(depth, 0.5 * (neighbors.yw - neighbors.xz));
    return true;
}

bool matchesRasterPlane(float depth, ivec2 offset, SurfacePlane plane) {
    float predictedStep = dot(vec2(offset), plane.slope);
    float tolerance = 6e-7 + 0.12 * abs(predictedStep);
    return depth >= 0.0 && depth < 1.0 && abs(depth - plane.depth - predictedStep) <= tolerance;
}

bool isScanSeed(ivec2 pixel, ivec2 offset, SurfacePlane plane) {
    ivec2 candidate = pixel + offset;
    vec3 guide = texelFetch(fullGuide, candidate, 0).xyz;
    if (guide.z > ScanSeedGuideLimit || !hasScanDepth(guide.x)) return false;

    float raster = texelFetch(rasterDepth, candidate, 0).r;
    float distance;
    return matchesRasterSurface(guide.xy, raster, distance) && matchesRasterPlane(raster, offset, plane);
}

bool findScanSeed(ivec2 pixel, ivec2 extent, ivec2 quadrant, SurfacePlane plane, out ivec2 offset, out vec4 color) {
    // Near-first taps support staggered grids as well as diagonal and axial rows.
    const ivec2 taps[36] = ivec2[](ivec2(1, 1), ivec2(1, 2), ivec2(2, 1), ivec2(2, 2), ivec2(1, 3), ivec2(3, 1),
        ivec2(2, 3), ivec2(3, 2), ivec2(1, 4), ivec2(4, 1), ivec2(3, 3), ivec2(2, 4), ivec2(4, 2), ivec2(3, 4),
        ivec2(4, 3), ivec2(1, 5), ivec2(5, 1), ivec2(2, 5), ivec2(5, 2), ivec2(4, 4), ivec2(3, 5), ivec2(5, 3),
        ivec2(1, 6), ivec2(6, 1), ivec2(2, 6), ivec2(6, 2), ivec2(4, 5), ivec2(5, 4), ivec2(3, 6), ivec2(6, 3),
        ivec2(5, 5), ivec2(4, 6), ivec2(6, 4), ivec2(5, 6), ivec2(6, 5), ivec2(6, 6));
    for (int i = 0; i < taps.length(); ++i) {
        offset = quadrant * taps[i];
        ivec2 candidate = pixel + offset;
        if (any(lessThan(candidate, ivec2(0))) || any(greaterThanEqual(candidate, extent))) continue;
        if (!isScanSeed(pixel, offset, plane)) continue;
        color = normalizedSplat(texelFetch(fullAccumulation, candidate, 0));
        if (color.a >= 0.20) return true;
    }
    return false;
}

vec4 closeScanPatch(ivec2 pixel, ivec2 extent, vec4 full, SurfacePlane plane, bool strongCenter) {
    // A hole requires measured centers in every quadrant and must be narrow in
    // at least one dimension. The wider axis can corroborate diagonal rows or
    // a lattice seam. Strong existing centers can also be levelled in place.
    ivec2 minOffset = ivec2(0);
    ivec2 maxOffset = ivec2(0);
    vec3 weightedColor = vec3(0.0);
    float weightSum = 0.0;
    const ivec2 quadrants[4] = ivec2[](ivec2(-1, -1), ivec2(1, 1), ivec2(1, -1), ivec2(-1, 1));
    for (int i = 0; i < 4; ++i) {
        ivec2 offset;
        vec4 seed;
        if (!findScanSeed(pixel, extent, quadrants[i], plane, offset, seed)) return vec4(0.0);
        minOffset = min(minOffset, offset);
        maxOffset = max(maxOffset, offset);
        if (!strongCenter && all(greaterThan(maxOffset - minOffset, ivec2(LocalScanPitch)))) return vec4(0.0);
        float weight = seed.a / dot(vec2(offset), vec2(offset));
        weightedColor += weight * seed.rgb;
        weightSum += weight;
    }
    vec3 fill = weightedColor / weightSum;
    vec3 color = mix(fill, full.rgb, smoothstep(0.08, 0.3, full.a));
    return vec4(color * ClosedSurfaceOpacity, ClosedSurfaceOpacity);
}

bool hasNearbyScan(ivec2 pixel, float fullOpacity) {
    if (fullOpacity > 0.0) return true;
    ivec2 extent = textureSize(halfGuide, 0);
    ivec2 anchor = ivec2(floor(0.5 * (vec2(pixel) + 0.5) - 0.5));
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            ivec2 tap = clamp(anchor + ivec2(x, y), ivec2(0), extent - 1);
            if (texelFetch(halfGuide, tap, 0).w > 0.0) return true;
        }
    }
    return false;
}

bool previousSurface(ivec2 extent, ivec2 historyExtent, SurfacePlane plane, float distance,
    out vec2 historyPixel, out float inverseDistance, out vec2 depthGradient) {
    vec2 currentPixelSize = 2.0 / vec2(extent);
    vec4 rasterClip = vec4(uv * 2.0 - 1.0, plane.depth, 1.0);
    vec4 previous = pc.previousClipFromCurrentClip * rasterClip;
    if (previous.w <= 0.0) return false;
    vec3 ndc = previous.xyz / previous.w;
    if (any(greaterThan(abs(ndc.xy), vec2(1.0))) || ndc.z < 0.0 || ndc.z > 1.0) return false;
    historyPixel = (ndc.xy * 0.5 + 0.5) * vec2(historyExtent) - 0.5;
    inverseDistance = 1.0 / (previous.w * distance);

    // A plane's reciprocal clip W is affine in screen space. Reproject two
    // adjacent positions so sloped surfaces can validate each history tap.
    vec4 previousX = previous + pc.previousClipFromCurrentClip * vec4(currentPixelSize.x, 0.0, plane.slope.x, 0.0);
    vec4 previousY = previous + pc.previousClipFromCurrentClip * vec4(0.0, currentPixelSize.y, plane.slope.y, 0.0);
    if (min(previousX.w, previousY.w) <= 0.0) return false;
    vec2 halfExtent = 0.5 * vec2(historyExtent);
    vec2 stepX = (previousX.xy / previousX.w - ndc.xy) * halfExtent;
    vec2 stepY = (previousY.xy / previousY.w - ndc.xy) * halfExtent;
    mat2 screenSteps = mat2(stepX, stepY);
    if (abs(determinant(screenSteps)) < 1e-4) return false;
    vec2 currentInverseDistances = 1.0 / distance + plane.slope / pc.depthMapping.y;
    vec2 previousInverseDistances = currentInverseDistances / vec2(previousX.w, previousY.w);
    depthGradient = (previousInverseDistances - inverseDistance) * inverse(screenSteps);
    return true;
}

vec4 reprojectClosure(ivec2 extent, SurfacePlane plane, float distance) {
    ivec2 historyExtent = textureSize(previousClosure, 0);
    vec2 historyPixel;
    float inverseDistance;
    vec2 depthGradient;
    if (!previousSurface(extent, historyExtent, plane, distance, historyPixel, inverseDistance, depthGradient))
        return vec4(0.0);

    ivec2 anchor = ivec2(floor(historyPixel));
    vec2 fraction = fract(historyPixel);
    vec4 history = vec4(0.0);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            ivec2 tap = anchor + ivec2(x, y);
            if (any(lessThan(tap, ivec2(0))) || any(greaterThanEqual(tap, historyExtent))) continue;
            float measuredDistance = texelFetch(previousDistance, tap, 0).r;
            if (!hasScanDepth(measuredDistance)) continue;
            float reciprocal = inverseDistance + dot(depthGradient, vec2(tap) - historyPixel);
            if (reciprocal <= 0.0) continue;
            float expectedDistance = 1.0 / reciprocal;
            float tolerance = max(0.018, 0.00175 * expectedDistance);
            if (abs(measuredDistance - expectedDistance) > tolerance) continue;
            float weight = (x == 0 ? 1.0 - fraction.x : fraction.x) * (y == 0 ? 1.0 - fraction.y : fraction.y);
            history += weight * texelFetch(previousClosure, tap, 0);
        }
    }

    // Rejected taps contribute no coverage. Partial support fades out faster,
    // without switching a thin history footprint off at a single threshold.
    history *= 0.94;
    return history * smoothstep(0.42, 0.72, history.a);
}

void main() {
    closureColor = vec4(0.0);
    closureDistance = 0.0;
    ivec2 extent = textureSize(rasterDepth, 0);
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    if (any(lessThan(pixel, ivec2(1))) || any(greaterThanEqual(pixel + 1, extent))) return;

    float raster = texelFetch(rasterDepth, pixel, 0).r;
    float distance;
    if (!rasterViewDistance(raster, distance) || !passesOccluder(distance, texelFetch(occluderDepth, pixel, 0).r)) return;

    vec4 full = normalizedSplat(texelFetch(fullAccumulation, pixel, 0));
    vec3 guide = full.a > 0.0 ? texelFetch(fullGuide, pixel, 0).xyz : vec3(EmptyViewDistance, 0.0, 1.0);
    if (full.a > 0.0 && !scanAtViewDistance(guide.xy, distance)) return;
    SurfacePlane plane;
    if (!fitRasterPlane(pixel, raster, distance, plane)) return;

    if (full.a >= ClosedSurfaceOpacity && rasterDetailSupport(pixel, full.a) > 0.0) {
        closureColor = vec4(full.rgb * ClosedSurfaceOpacity, ClosedSurfaceOpacity);
    } else if (hasNearbyScan(pixel, full.a)) {
        bool strongCenter = full.a >= 0.3 && guide.z <= ScanSeedGuideLimit;
        closureColor = closeScanPatch(pixel, extent, full, plane, strongCenter);
    }
    if (closureColor.a == 0.0 && pc.historyValid != 0u) {
        closureColor = reprojectClosure(extent, plane, distance);
        if (closureColor.a > 0.0) {
            float keepCurrentColor = smoothstep(0.08, 0.3, full.a);
            closureColor.rgb = mix(closureColor.rgb, full.rgb * closureColor.a, keepCurrentColor);
        }
    }
    if (closureColor.a > 0.0) closureDistance = distance;
}
