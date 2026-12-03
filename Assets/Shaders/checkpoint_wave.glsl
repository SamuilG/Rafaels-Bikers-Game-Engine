#ifndef STEER_CHECKPOINT_WAVE
#define STEER_CHECKPOINT_WAVE

const uint checkpointWaveDrawBit = 0x80000000u;
const float checkpointFullTurn = 6.28318530718;

struct CheckpointSpiralPosition {
    float radius;
    float horizontalRadius;
    float turns;
};

CheckpointSpiralPosition checkpointSpiralPosition(vec3 local) {
    float horizontalRadius = length(local.xz);
    float turns = local.x == 0.0 ? 0.25 * sign(local.z) : atan(local.z, local.x) / checkpointFullTurn;
    return CheckpointSpiralPosition(length(local), horizontalRadius, turns);
}

float checkpointWavePulse(CheckpointSpiralPosition point, float waveRadius, float halfWidth, float rotation) {
    float width = max(halfWidth, 0.001);
    float pitch = 3.0 * width;
    float reach = (point.radius - waveRadius) / pitch;
    if (reach <= -1.20 || reach >= 0.52 || point.horizontalRadius <= 0.04 * width) return 0.0;

    // One full turn adds a fixed radial distance to the crest. Wrapping the
    // distance between turns keeps the arm continuous across the azimuth seam.
    float spiral = reach - point.turns - rotation / checkpointFullTurn;
    float distanceToFront = (fract(spiral + 0.5) - 0.5) * pitch / width;
    if (abs(distanceToFront) >= 1.0) return 0.0;
    float radialFade = smoothstep(-1.20, -0.85, reach) * (1.0 - smoothstep(0.14, 0.52, reach));
    float axisFade = smoothstep(0.04, 0.40, point.horizontalRadius / width);

    // Keep the signed sine profile on each arm, with a softened recoil.
    const float crestPhase = 0.29289322; // 1 - pow(0.25, 0.25)
    float phase = crestPhase + distanceToFront * (distanceToFront < 0.0 ? crestPhase : 1.0 - crestPhase);
    float shape = 1.0 - fract(phase);
    float squared = shape * shape;
    return sin(checkpointFullTurn * squared * squared) * smoothstep(0.0, 0.19, phase) * radialFade * axisFade;
}

float checkpointRingFlicker(float phase) {
    float beats = 0.52 + 0.33 * sin(11.0 * phase) + 0.15 * sin(5.0 * phase + 1.6);
    return mix(0.15, 0.64, smoothstep(0.27, 0.79, beats));
}

float checkpointRingPulse(float radius, float waveRadius, float halfWidth, float phase) {
    float front = abs(radius - waveRadius * 1.20) / max(0.44 * halfWidth, 0.001);
    if (front >= 1.0) return 0.0;
    float envelope = 0.5 + 0.5 * cos(0.5 * checkpointFullTurn * front);
    return envelope * checkpointRingFlicker(phase);
}

vec3 checkpointRingOffset(vec3 local, float radius, vec4 wave) {
    if (wave.z <= 0.0) return vec3(0.0);
    float strength = wave.z * checkpointRingPulse(radius, wave.x, wave.y, wave.w);
    return local * (strength / max(0.001, radius));
}

vec3 checkpointSpiralOffset(vec3 local, CheckpointSpiralPosition point, vec4 wave) {
    if (wave.z <= 0.0) return vec3(0.0);
    float spiral = checkpointWavePulse(point, wave.x, wave.y, wave.w);
    if (spiral == 0.0) return vec3(0.0);
    vec3 radial = local / max(0.001, point.radius);
    vec3 tangent = vec3(local.z, 0.0, -local.x) / max(0.001, point.horizontalRadius);

    // Neighboring vertices move coherently through a continuous phase.
    float band = (local.y + local.z * 0.17) * 3.0;
    float sideways = sin(band * 2.13 + wave.w);
    float stretch = 0.5 + 0.5 * sin(band * 1.27 - wave.w * 2.0);
    vec3 drift = vec3(sideways * 0.16, -0.05 - 0.21 * stretch, -sideways * 0.11);
    vec3 spiralDirection = radial * (0.64 + stretch * 0.18) + tangent * 0.18 + drift;
    return spiralDirection * (spiral * wave.z);
}

vec4 checkpointWaveSample(float radius, vec4 shape) {
    return vec4(radius, shape.x, shape.y * shape.z, shape.w);
}

vec3 displaceCheckpointVertex(vec3 world, vec4 centerAndRadius, vec4 shape) {
    vec3 local = world - centerAndRadius.xyz;
    vec4 wave = checkpointWaveSample(centerAndRadius.w, shape);
    CheckpointSpiralPosition point = checkpointSpiralPosition(local);
    return world + checkpointSpiralOffset(local, point, wave) + checkpointRingOffset(local, point.radius, wave);
}
#endif
