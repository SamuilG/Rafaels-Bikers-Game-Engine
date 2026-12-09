#ifndef STEER_SCAN_GAUSSIAN_RASTER_GLSL
#define STEER_SCAN_GAUSSIAN_RASTER_GLSL

layout(push_constant) uniform GaussianResolve {
    vec2 depthMapping;
    uint srgbOutput;
    uint backdrop;
    mat4 previousClipFromCurrentClip;
    uint historyValid;
} pc;

const float ClosedSurfaceOpacity = 0.98;

bool passesOccluder(float distance, float depth) {
    if (depth >= 1.0) return true;
    float inverseDepthTerm = pc.depthMapping.y / distance;
    // Match the point raster bias and allow for the rounding of the half-float guide.
    float tolerance = 2e-6 + 0.00055 * abs(inverseDepthTerm);
    return pc.depthMapping.x + inverseDepthTerm <= depth + tolerance;
}

bool rasterViewDistance(float depth, out float viewDistance) {
    viewDistance = 0.0;
    if (depth < 0.0 || depth >= 1.0 || depth >= pc.depthMapping.x) return false;
    viewDistance = pc.depthMapping.y / (depth - pc.depthMapping.x);
    return hasScanDepth(viewDistance);
}

bool scanAtViewDistance(vec2 scanDepths, float viewDistance) {
    // Both ends of the scan guide must fit the live surface. An overlapping
    // near/far pair cannot borrow the front layer's raster detail.
    float tolerance = max(0.025, 0.0025 * viewDistance);
    vec2 depthError = abs(vec2(scanDepths.x, -scanDepths.y) - viewDistance);
    return hasScanDepth(scanDepths.x) && all(lessThanEqual(depthError, vec2(tolerance)));
}

bool matchesRasterSurface(vec2 scanDepths, float depth, out float viewDistance) {
    return rasterViewDistance(depth, viewDistance) && scanAtViewDistance(scanDepths, viewDistance);
}

bool planarDepthPair(float middle, vec2 neighbors) {
    vec2 slope = (neighbors - middle) * vec2(-1.0, 1.0);
    float tolerance = 4e-7 + 0.18 * max(abs(slope.x), abs(slope.y));
    return abs(slope.x - slope.y) <= tolerance;
}

const ivec2 axialNeighbors[4] = ivec2[](ivec2(-1, 0), ivec2(1, 0), ivec2(0, -1), ivec2(0, 1));

float rasterDetailSupport(ivec2 pixel, float fullOpacity) {
    // Require real, nearly opaque full-resolution support. Filtered coverage
    // in the gaps between returns must never reveal the live scene.
    float opacitySupport = smoothstep(0.86, 0.98, fullOpacity);
    if (opacitySupport <= 0.0) return 0.0;
    ivec2 extent = textureSize(rasterDepth, 0);
    if (any(lessThan(pixel, ivec2(1))) || any(greaterThanEqual(pixel + 1, extent))) return 0.0;

    float centerDepth = texelFetch(rasterDepth, pixel, 0).r;
    vec3 centerGuide = texelFetch(fullGuide, pixel, 0).xyz;
    float centerDistance;
    if (!matchesRasterSurface(centerGuide.xy, centerDepth, centerDistance)) return 0.0;

    // A continuous surface seen at a grazing angle can change view distance
    // rapidly. Check its normalized-depth slopes on both sides below.
    float maximumDepthStep = max(0.035, 0.08 * centerDistance);
    float centerCoverage = 1.0 - centerGuide.z;
    vec4 neighborDepths;
    for (int i = 0; i < 4; ++i) {
        ivec2 neighbor = pixel + axialNeighbors[i];
        vec3 guide = texelFetch(fullGuide, neighbor, 0).xyz;
        float depth = texelFetch(rasterDepth, neighbor, 0).r;
        float distance;
        if (!matchesRasterSurface(guide.xy, depth, distance) || abs(distance - centerDistance) > maximumDepthStep)
            return 0.0;
        neighborDepths[i] = depth;
        centerCoverage += 1.0 - guide.z;
    }
    if (!planarDepthPair(centerDepth, neighborDepths.xy) || !planarDepthPair(centerDepth, neighborDepths.zw))
        return 0.0;

    // A single center, even repeated in the scan buffer, cannot fill this cross footprint.
    float densitySupport = smoothstep(0.34, 0.60, 0.2 * centerCoverage);
    return opacitySupport * densitySupport;
}

#endif
