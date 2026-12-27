#version 450
#extension GL_GOOGLE_include_directive : require
#include "ddgi_common.glsl"

layout(push_constant) uniform Camera { mat4 viewProjection; uvec4 flags; } pc;
layout(location = 0) out vec2 disc;
layout(location = 1) flat out vec3 tint;
layout(location = 2) flat out uint detail;

const vec2 corners[6] = vec2[6](
    vec2(-1, -1), vec2(1, -1), vec2(1, 1),
    vec2(-1, -1), vec2(1, 1), vec2(-1, 1)
);

void main() {
    uint id = uint(gl_InstanceIndex);
    bool local = pc.flags.y != 0u;
    uint task = 0u;
    if (local) {
        task = updateTask(id);
        if ((task & DDGI_LOCAL) == 0u) {
            gl_Position = vec4(0, 0, -1, 1);
            return;
        }
        id = task & 0xffffu;
    }
    float state = probeState(id);
    if (!local && state <= 0.0 && pc.flags.x == 0u) {
        gl_Position = vec4(0, 0, -1, 1);
        return;
    }
    vec4 center = pc.viewProjection * vec4(probePosition(id), 1.0);
    disc = corners[gl_VertexIndex];
    vec2 viewport = vec2(pc.flags.zw);
    // Bound the projected radius so close markers do not obscure the scene.
    detail = fineProbe(id) ? 1u : 0u;
    vec3 spacing = probeSpacing(id);
    float cell = min(spacing.x, min(spacing.y, spacing.z));
    float radius = clamp(0.039 * cell * viewport.y / max(center.w, 0.001), 2.5, 6.5);
    gl_Position = center;
    gl_Position.xy += disc * (2.0 * radius / viewport) * center.w;

    // Scene-linear colors keep the state hues distinct after exposure and ACES.
    if (local) tint = (task & DDGI_PRIORITY) != 0u ? vec3(0.52, 0.003, 0.35) : vec3(0.007, 0.38, 0.025);
    else if (state < 0.0) tint = vec3(0.40, 0.008, 0.006);
    else if (state == 0.0) tint = vec3(0.075);
    else if (length(probeOffset(id)) > 1e-5) tint = vec3(0.40, 0.085, 0.002);
    else tint = vec3(0.002, 0.25, 0.32);
}
