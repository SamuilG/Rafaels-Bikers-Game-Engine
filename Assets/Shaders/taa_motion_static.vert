#version 450
#extension GL_GOOGLE_include_directive : require
#include "taa_common.glsl"

layout(location = 0) in vec3 position;
layout(location = 1) in mat4 objectToWorld;

void main() {
    // Immutable geometry moves only with the camera. Reuse the G-buffer's
    // instance stream, including its firstInstance offsets after GPU culling.
    vec4 world = objectToWorld * vec4(position, 1.0);
    gl_Position = camera.currentViewProjection * world;
    previousClip = camera.previousViewProjection * world;
    historyValid = uint(camera.parameters.y);
}
