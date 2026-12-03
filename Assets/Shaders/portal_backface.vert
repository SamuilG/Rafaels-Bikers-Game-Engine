#version 450

#extension GL_EXT_scalar_block_layout : require

#include "portal_aperture.glsl"

layout(scalar, set = 0, binding = 0) uniform UScene {
    mat4 camera;
    mat4 projection;
    mat4 projCam;
} uScene;

layout(push_constant) uniform PortalBackface {
    mat4 transform;
    vec4 portalParams;
    vec4 clipPlane;
} pc;

layout(location = 0) out vec2 surfaceUv;
layout(location = 1) out vec3 viewPosition;
layout(location = 2) flat out vec3 viewRight;
layout(location = 3) flat out vec3 viewUp;
layout(location = 4) flat out vec3 viewNormal;
layout(location = 5) flat out float surfaceAspect;
layout(location = 6) out float clipDistance;
layout(location = 7) flat out vec2 facetSeed;

const ivec2 corners[4] = ivec2[](
    ivec2(0, 0), ivec2(1, 0), ivec2(1, 1), ivec2(0, 1)
);
const ivec3 triangles[4] = ivec3[](
    ivec3(0, 1, 2), ivec3(2, 3, 0), ivec3(0, 1, 3), ivec3(1, 2, 3)
);

vec2 Drift(vec2 seed, float time) {
    vec2 frequency = mix(vec2(0.30), vec2(0.76),
        vec2(PortalHash(seed + 2.41), PortalHash(seed + 9.18)));
    vec2 phase = 6.283185 * vec2(PortalHash(seed + 5.33), PortalHash(seed + 7.02));
    return sin(phase + frequency * time);
}

vec2 GridPoint(ivec2 index, int gridSide, float phase, float time) {
    vec2 seed = vec2(index) + phase;
    vec2 jitter = vec2(PortalHash(seed + 1.72), PortalHash(seed + 3.67)) - 0.5;
    // Less than a quarter cell per axis keeps adjoining triangles from folding.
    vec2 offset = jitter * 0.28 + 0.095 * Drift(seed, time);
    bvec2 boundary = equal(index * (gridSide - index), ivec2(0));
    return (vec2(index) + mix(offset, vec2(0.0), boundary)) / float(gridSide) - 0.5;
}

void main() {
    float time = pc.portalParams.x;
    float phase = pc.portalParams.y;
    int gridSide = int(pc.portalParams.z);
    ivec2 cell = ivec2(gl_InstanceIndex % gridSide, gl_InstanceIndex / gridSide);
    int halfCell = gl_VertexIndex / 9;
    int part = gl_VertexIndex % 9 / 3;
    int corner = gl_VertexIndex % 3;
    int diagonal = PortalHash(vec2(cell) + phase + 8.27) < 0.5 ? 0 : 2;
    ivec3 triangle = triangles[diagonal + halfCell];
    vec2 seed = vec2(cell) + vec2(0.37, 0.61) * float(halfCell) + phase;
    vec2 local;
    if (PortalHash(seed + 6.43) < 0.42) {
        // Splitting around an interior point adds small facets without moving shared edges.
        vec2 weights = vec2(PortalHash(seed + 4.82), PortalHash(seed + 1.56)) - 0.5;
        weights = vec2(1.0 / 3.0) + 0.17 * weights + 0.036 * Drift(seed + 3.87, time);
        vec2 points[3] = vec2[](
            GridPoint(cell + corners[triangle.x], gridSide, phase, time),
            GridPoint(cell + corners[triangle.y], gridSide, phase, time),
            GridPoint(cell + corners[triangle.z], gridSide, phase, time)
        );
        vec2 center = points[0] + (points[1] - points[0]) * weights.x + (points[2] - points[0]) * weights.y;
        local = corner == 2 ? center : points[(part + corner) % 3];
    } else {
        // Collapse the two unused primitives of an unsplit facet.
        local = GridPoint(cell + corners[triangle[part == 0 ? corner : 0]], gridSide, phase, time);
    }
    facetSeed = seed + vec2(13.24, 7.83) * float(part);
    vec4 world = pc.transform * vec4(local, 0.0, 1.0);
    mat3 viewBasis = mat3(uScene.camera * pc.transform);
    surfaceUv = vec2(local.x, -local.y) + 0.5;
    viewPosition = (uScene.camera * world).xyz;
    viewRight = normalize(viewBasis[0]);
    viewUp = normalize(viewBasis[1]);
    viewNormal = -normalize(viewBasis[2]);
    surfaceAspect = length(pc.transform[0].xyz) / max(length(pc.transform[1].xyz), 0.0001);
    clipDistance = dot(pc.clipPlane, world);
    gl_Position = uScene.projCam * world;
}
