#ifndef STEER_OCCLUSION_TEST_GLSL
#define STEER_OCCLUSION_TEST_GLSL

// The AABB is in world space. Use exactly the matrix and positive-height
// viewport of this frame's depth prepass (including any subpixel jitter).
bool Occluded(sampler2D pyramid, mat4 projCam, vec3 center, vec3 extent, vec2 nativeSize) {
    vec4 c = projCam * vec4(center, 1.0);
    vec4 x = projCam[0] * extent.x;
    vec4 y = projCam[1] * extent.y;
    vec4 z = projCam[2] * extent.z;
    if (!(c.w - abs(x.w) - abs(y.w) - abs(z.w) > 1e-5)) return false;

    // Keep z and w paired at each corner. Independent clip-space bounds
    // would greatly underestimate the closest depth at long distances.
    vec3 lo = vec3(1.0), hi = vec3(-1.0);
    for (int i = 0; i < 8; ++i) {
        vec4 clip = c + ((i & 1) == 0 ? -x : x)
                      + ((i & 2) == 0 ? -y : y)
                      + ((i & 4) == 0 ? -z : z);
        vec3 ndc = clip.xyz / clip.w;
        lo = min(lo, ndc);
        hi = max(hi, ndc);
    }
    // Leave clipping to the rasterizer when a box touches any frustum plane.
    if (!all(greaterThan(lo, vec3(-1.0, -1.0, 0.0))) ||
        !all(lessThan(hi, vec3(1.0)))) return false;

    // Expand by a pixel to cover rasterization and projection roundoff.
    // Index from native pixels, not normalized UVs of the padded pyramid.
    ivec2 first = ivec2(floor((lo.xy * 0.5 + 0.5) * nativeSize)) - 1;
    ivec2 last  = ivec2(floor((hi.xy * 0.5 + 0.5) * nativeSize)) + 1;
    if (any(lessThan(first, ivec2(0))) || any(greaterThanEqual(last, ivec2(nativeSize)))) return false;

    ivec2 span = last - first;
    // mip 0 covers 4x4 pixels. Choose ceil(log2(maxSpan / 4)).
    int mip = clamp(findMSB(max(span.x, span.y) - 1) - 1, 0, textureQueryLevels(pyramid) - 1);
    ivec2 a = first >> (mip + 2);
    ivec2 b = last  >> (mip + 2);
    // Four corner reads are sufficient only if they cover every touched tile.
    if (any(greaterThan(b - a, ivec2(1)))) return false;
    float maxDepth = max(max(texelFetch(pyramid, a, mip).r, texelFetch(pyramid, b, mip).r),
                         max(texelFetch(pyramid, ivec2(a.x, b.y), mip).r,
                             texelFetch(pyramid, ivec2(b.x, a.y), mip).r));
    return lo.z > maxDepth + 2e-6;
}
#endif
