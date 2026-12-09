#version 460

layout(location = 0) in vec4 position;
layout(location = 1) in vec4 albedo;
layout(location = 0) noperspective out vec2 shapeCoord;
layout(location = 1) flat out vec3 pointColor;
layout(location = 2) flat out uint pointIsGaussian;

layout(push_constant) uniform ScanOverlay {
    mat4 clipFromWorld;
    vec4 beamOrigin;
    vec2 invExtent;
    uint srgbOutput;
    uint mode;
} pc;

const uint Backdrop = 0u;
const uint Beam = 2u;
const uint Gaussian = 3u;
const uint Captured = 4u;
const vec2 corners[4] = vec2[](vec2(-1.0, -1.0), vec2(1.0, -1.0),
    vec2(-1.0, 1.0), vec2(1.0, 1.0));

void main() {
    vec2 corner = corners[gl_VertexIndex];
    shapeCoord = corner;
    pointColor = albedo.rgb;
    pointIsGaussian = 0u;
    if (pc.mode == Backdrop) {
        gl_Position = vec4(corner, 0.0, 1.0);
        return;
    }

    vec4 hit = pc.clipFromWorld * vec4(position.xyz, 1.0);
    gl_Position = vec4(0.0, 0.0, -1.0, 1.0);
    if (position.w <= 0.0 || hit.w <= 0.0 || hit.z < 0.0) return;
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
        bool isGaussian = pc.mode == Gaussian || (pc.mode == Captured && albedo.w == 2.0);
        pointIsGaussian = uint(isGaussian);
        float diameterPixels = isGaussian ? 5.0 : 3.4;
        hit.xy += corner * pc.invExtent * (diameterPixels * hit.w);
        gl_Position = hit;
    }
}
