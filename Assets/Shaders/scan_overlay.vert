#version 460
#extension GL_GOOGLE_include_directive : require
#include "scan_surface.glsl"

layout(location = 0) in vec4 position;
layout(location = 1) in vec4 colorAndStyle;
layout(location = 0) noperspective out vec2 shapeCoord;
layout(location = 1) flat out vec3 pointColor;
layout(location = 2) flat out uint pointShape;
layout(location = 3) out vec2 surfaceCoord;
layout(location = 4) flat out vec2 pointCenterPixels;
layout(location = 5) noperspective out float affineInverseViewDistance;

layout(push_constant) uniform ScanOverlay {
    mat4 clipFromWorld;
    vec4 beamOrigin;
    vec2 invExtent;
    uint srgbOutput;
    uint mode;
    float restrictedMinRadiusPixels;
    float restrictedBillboardScale;
} pc;

const uint Backdrop = 0u;
const uint Beam = 2u;
const uint Gaussian = 3u;
const uint Captured = 4u;
const uint CapturedRestricted = 5u;
const uint CapturedRound = 6u;
const uint CapturedRestrictedRound = 7u;
const uint AccumulateGaussian = 8u;
const uint AccumulateRestrictedGaussian = 9u;
const uint SurfaceShape = 2u;
const float MaxSurfaceRadiusPixels = 4.0;
const vec2 corners[4] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0),
    vec2(-1.0, 1.0), vec2(1.0, 1.0));

vec4 projectSurfaceCorner(vec4 hit, vec2 corner, bool restricted, float radiusLimit,
    out bool affineSurface, out float inverseGuideDistance) {
    affineSurface = false;
    inverseGuideDistance = 0.0;
    vec3 normal = unpackScanNormal(colorAndStyle.w);
    vec3 up = abs(normal.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
    vec3 tangent = normalize(cross(up, normal));
    vec4 axisX = pc.clipFromWorld * vec4(tangent * position.w, 0.0);
    vec4 axisY = pc.clipFromWorld * vec4(cross(normal, tangent) * position.w, 0.0);

    // Bound the projected quad before its perspective divide. Keep the disk
    // in front of the near plane so large, close splats cannot explode.
    vec2 centerNdc = hit.xy / hit.w;
    vec2 deltaX = axisX.xy - centerNdc * axisX.w;
    vec2 deltaY = axisY.xy - centerNdc * axisY.w;
    vec2 deltaNdc = abs(deltaX) + abs(deltaY);
    vec2 pixelNumerator = deltaNdc / (2.0 * pc.invExtent);
    float wSpan = abs(axisX.w) + abs(axisY.w);
    float screenLimit = radiusLimit * hit.w /
        max(max(pixelNumerator.x, pixelNumerator.y) + radiusLimit * wSpan, 1e-6);
    float nearLimit = hit.z / max(abs(axisX.z) + abs(axisY.z), 1e-6);
    float eyeLimit = 0.5 * hit.w / max(wSpan, 1e-6);
    float desiredScale = 1.0;
    if (restricted) {
        vec2 ellipseNumerator = sqrt(deltaX * deltaX + deltaY * deltaY) / (2.0 * pc.invExtent);
        float extentPixels = max(ellipseNumerator.x, ellipseNumerator.y);
        // Scale both tangents equally to keep the ellipse on its original plane.
        desiredScale = max(1.0, pc.restrictedMinRadiusPixels * hit.w / max(extentPixels, 1e-6));
    }
    float scale = min(desiredScale, min(screenLimit, min(nearLimit, eyeLimit)));
    vec4 perspectiveCorner = hit + scale * (corner.x * axisX + corner.y * axisY);
    if (!restricted || hit.z > hit.w) return perspectiveCorner;

    // Find the projected principal radii after clipping. The perspective
    // denominator can further compress the radius toward the far edge.
    float projectionScale = scale / hit.w;
    vec2 pixelAxisX = deltaX * projectionScale / (2.0 * pc.invExtent);
    vec2 pixelAxisY = deltaY * projectionScale / (2.0 * pc.invExtent);
    vec2 rowX = vec2(pixelAxisX.x, pixelAxisY.x);
    vec2 rowY = vec2(pixelAxisX.y, pixelAxisY.y);
    float xx = dot(rowX, rowX);
    float yy = dot(rowY, rowY);
    float xy = dot(rowX, rowY);
    float minRadius = pc.restrictedMinRadiusPixels;
    float requiredRadius = minRadius * (1.0 + projectionScale * wSpan);
    float requiredSq = requiredRadius * requiredRadius;
    vec2 slack = vec2(xx, yy) - requiredSq;
    if (all(greaterThanEqual(slack, vec2(0.0))) && slack.x * slack.y >= xy * xy) return perspectiveCorner;

    // The old tangent quad can lose its thin axis at grazing angles or lose
    // both axes when clipped close to the camera. Repair only its screen shape.
    affineSurface = true;
    float majorSq = 0.5 * (xx + yy + length(vec2(xx - yy, 2.0 * xy)));
    float major = sqrt(majorSq);
    float minor = major > 1e-5 ? abs(determinant(mat2(pixelAxisX, pixelAxisY))) / major : 0.0;
    vec2 eigenvector = xx >= yy ? vec2(majorSq - yy, xy) : vec2(xy, majorSq - xx);
    float eigenvectorSq = dot(eigenvector, eigenvector);
    vec2 majorAxis = eigenvectorSq > 1e-12 ? eigenvector * inversesqrt(eigenvectorSq) : vec2(1.0, 0.0);
    vec2 minorAxis = vec2(-majorAxis.y, majorAxis.x);
    float minorRadius = clamp(minor, minRadius, radiusLimit);
    // Bound the ellipse itself, including a rotated major axis, to the active screen limit.
    float minorRadiusSq = minorRadius * minorRadius;
    vec2 majorCapSq = minorRadiusSq + max(radiusLimit * radiusLimit - minorRadiusSq, 0.0)
        / max(majorAxis * majorAxis, vec2(1e-6));
    float majorRadius = min(max(major, minRadius), sqrt(max(0.0, min(majorCapSq.x, majorCapSq.y))));
    vec2 offset = corner.x * majorAxis * majorRadius + corner.y * minorAxis * minorRadius;

    // Carry over the depth variation of the capped tangent shape, centered
    // on the original hit. A collapsed direction gets no artificial gradient.
    float centerDepth = hit.z / hit.w;
    vec2 depthGradient = vec2(0.0);
    vec2 relativeWGradient = vec2(0.0);
    if (major > 1e-5) {
        vec2 sourceMajor = vec2(dot(majorAxis, pixelAxisX), dot(majorAxis, pixelAxisY)) / major;
        vec2 tangentDepth = (vec2(axisX.z, axisY.z) - centerDepth * vec2(axisX.w, axisY.w)) * projectionScale;
        vec2 relativeTangentW = vec2(axisX.w, axisY.w) * projectionScale;
        depthGradient.x = dot(sourceMajor, tangentDepth);
        relativeWGradient.x = dot(sourceMajor, relativeTangentW);
        if (minor > 1e-5) {
            vec2 sourceMinor = vec2(-sourceMajor.y, sourceMajor.x);
            if (dot(minorAxis, pixelAxisX * sourceMinor.x + pixelAxisY * sourceMinor.y) < 0.0) sourceMinor = -sourceMinor;
            depthGradient.y = dot(sourceMinor, tangentDepth);
            relativeWGradient.y = dot(sourceMinor, relativeTangentW);
        }
    }
    float depthSpan = dot(abs(depthGradient), vec2(1.0));
    float depthScale = min(1.0, min(centerDepth, 1.0 - centerDepth) / max(depthSpan, 1e-6));
    // Raster clip W stays fixed on this repaired quad. The guide instead follows
    // the same tangent and clipping scale as the unbiased depth d = A + B / W.
    inverseGuideDistance = (1.0 - dot(relativeWGradient, corner) * depthScale) / hit.w;
    return vec4(hit.xy + offset * (2.0 * pc.invExtent * hit.w),
        hit.z + dot(depthGradient, corner) * depthScale * hit.w, hit.w);
}

void main() {
    vec2 corner = corners[gl_VertexIndex];
    shapeCoord = corner;
    surfaceCoord = corner;
    pointColor = colorAndStyle.rgb;
    pointShape = 0u;
    affineInverseViewDistance = 0.0;
    if (pc.mode == Backdrop) {
        gl_Position = vec4(corner, 0.0, 1.0);
        return;
    }

    gl_Position = vec4(0.0, 0.0, -1.0, 1.0);
    bool accumulating = pc.mode == AccumulateGaussian || pc.mode == AccumulateRestrictedGaussian;
    bool roundOnly = pc.mode == CapturedRound || pc.mode == CapturedRestrictedRound;
    bool capturedGaussian = colorAndStyle.w >= ScanBillboardTag;
    if (position.w <= 0.0 || (accumulating && !capturedGaussian) || (roundOnly && capturedGaussian)) return;

    vec4 hit = pc.clipFromWorld * vec4(position.xyz, 1.0);
    if (hit.w <= 0.0 || hit.z < 0.0) return;
    if (accumulating) pointCenterPixels = (0.5 * hit.xy / hit.w + 0.5) / pc.invExtent;

    bool restricted = pc.mode == CapturedRestricted || pc.mode == CapturedRestrictedRound
        || pc.mode == AccumulateRestrictedGaussian;
    bool captured = pc.mode == Captured || pc.mode == CapturedRestricted || accumulating;
    bool isGaussian = pc.mode == Gaussian || (captured && capturedGaussian);
    bool isSurface = isGaussian && colorAndStyle.w >= ScanSurfaceTag;
    bool affineSurface = false;
    if (isSurface) {
        float radiusLimit = restricted ? max(MaxSurfaceRadiusPixels, pc.restrictedMinRadiusPixels) : MaxSurfaceRadiusPixels;
        vec2 clipLimit = hit.w * (vec2(1.0) + 2.0 * radiusLimit * pc.invExtent);
        if (any(greaterThan(abs(hit.xy), clipLimit))) return;
        hit = projectSurfaceCorner(hit, corner, restricted, radiusLimit, affineSurface, affineInverseViewDistance);
    }

    // Keep the return visible at the surface's depth despite depth quantization.
    hit.z = max(0.0, hit.z - 0.000002 * hit.w);

    if (pc.mode == Beam) {
        if (gl_InstanceIndex % 19 != 0) return;
        vec4 launch = pc.clipFromWorld * pc.beamOrigin;
        if (launch.w <= 0.0 || launch.z < 0.0) return;
        vec2 direction = (hit.xy / hit.w - launch.xy / launch.w) / pc.invExtent;
        if (dot(direction, direction) < 1.0) return;
        vec2 right = normalize(vec2(-direction.y, direction.x));
        vec4 endpoint = corner.x < 0.0 ? launch : hit;
        endpoint.xy += corner.y * right * pc.invExtent * (1.8 * endpoint.w);
        shapeCoord = vec2(0.5 + 0.5 * corner.x, corner.y);
        gl_Position = endpoint;
    } else {
        pointShape = isSurface && !affineSurface ? SurfaceShape : uint(isGaussian);
        if (!isSurface) {
            float diameterPixels = isGaussian ? 5.0 : 3.4;
            if (restricted) diameterPixels *= pc.restrictedBillboardScale;
            hit.xy += corner * pc.invExtent * (diameterPixels * hit.w);
        }
        gl_Position = hit;
    }
}
