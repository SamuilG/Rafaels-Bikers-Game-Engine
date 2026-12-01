#version 450

layout(location = 0) in vec2 uv;
layout(location = 0) out vec2 motion;
layout(set = 0, binding = 0) uniform sampler2D sceneDepth;
layout(set = 0, binding = 1) uniform sampler2D packedMotion;
layout(push_constant) uniform MotionReprojection {
    mat4 sceneToPreviousClip;
    mat4 skyToPreviousClip;
} reprojection;

void main() {
    vec4 velocity = texture(packedMotion, uv);
    if (velocity.w < 0.5) {
        float depth = texture(sceneDepth, uv).r;
        vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
        // Geometry without a motion sample still moves with the camera.
        // Sky uses a camera-relative direction so translation cancels.
        vec4 previous = depth >= 1.0 ? reprojection.skyToPreviousClip * clip
                                    : reprojection.sceneToPreviousClip * clip;
        velocity.xy = previous.w > 0.0 ? (previous.xy / previous.w * 0.5 + 0.5) - uv : vec2(0.0);
    }
    motion = clamp(velocity.xy * vec2(textureSize(packedMotion, 0)), vec2(-65504.0), vec2(65504.0));
}
