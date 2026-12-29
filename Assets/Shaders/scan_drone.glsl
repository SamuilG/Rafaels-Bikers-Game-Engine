layout(push_constant) uniform ScanDrone {
    mat4 clipFromDrone;
    vec4 eyeAndTime;
    vec4 viewportAndModes;
    vec4 lensAndScale;
    vec4 upAndDepth;
} pc;

const int hull = 0, beam = 1, contact = 2, hiddenMarker = 3;
const vec3 emitter = vec3(0.0, -0.09, -0.32);

// The overlay has no distance cutoff. Keep distant vertices on the far
// plane so nearer player geometry still wins the depth test.
vec4 projectDrone(vec3 position) {
    vec4 clip = pc.clipFromDrone * vec4(position, 1.0);
    if (pc.viewportAndModes.z > 0.5) clip.z = min(clip.z, clip.w);
    return clip;
}
