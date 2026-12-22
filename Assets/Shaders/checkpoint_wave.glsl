#ifndef STEER_CHECKPOINT_WAVE
#define STEER_CHECKPOINT_WAVE

const uint checkpointWaveDrawBit = 0x80000000u;
const uint checkpointMarkerDrawBit = 0x40000000u;
const uint checkpointParticleDrawBit = 0x20000000u;
const float checkpointFullTurn = 6.28318530718;
const float checkpointTearThreshold = 0.30;
// Tilt the spiral so that it sweeps up the rider as well as around the bike.
const vec3 checkpointAxis = vec3(0.0, 0.80, -0.60);

// The pose and the loose flakes share one disturbed reflection. Long swells
// run across the outline, with shorter counter-waves dying away first.
// Use frozen coordinates so the crests stay continuous across material seams.
vec3 checkpointRipplePhase(vec3 p, float age) {
    float crossWave = dot(p.xz, vec2(2.6, -1.9));
    float bend = sin(crossWave + p.y * 3.8 - age * 2.7);
    return vec3(12.0 * p.y + 1.2 * bend + crossWave - 6.8 * age,
                18.5 * p.y - 1.4 * bend - 0.7 * crossWave + 8.5 * age,
                42.0 * p.y + 2.1 * bend + 1.6 * crossWave - 11.3 * age);
}

float checkpointChop(float age) {
    return smoothstep(0.38, 1.05, age) * (1.0 - smoothstep(1.16, 3.02, age));
}

vec3 checkpointRipple(vec3 local, vec2 timing) {
    float age = timing.x;
    if (age >= 3.02 || age <= 0.30 || timing.y <= 0.0) return vec3(0);
    vec3 phase = checkpointRipplePhase(local / timing.y, age);
    vec3 waves = sin(phase);
    waves.z *= 1.0 - smoothstep(1.10, 2.38, age);
    vec2 drift = vec2(0.14, 0.094) * waves.x + vec2(-0.061, 0.10) * waves.y
               + vec2(0.040, -0.021) * waves.z;
    float bob = 0.026 * cos(phase.x) + 0.015 * waves.y;
    return vec3(drift.x, bob, drift.y) * (timing.y * checkpointChop(age));
}

// Broad portions of the image resolve together as the water settles.
float checkpointAssemblyOrder(vec3 local, float radius) {
    vec3 p = local / max(0.1, radius);
    return clamp(0.46 + 0.51 * p.y + 0.16 * sin(dot(p, vec3(3.6, 8.0, -2.1)))
                 + 0.095 * cos(dot(p, vec3(-4.5, 16.0, 3.2))), 0.0, 1.0);
}

float checkpointArrival(float order) {
    return 1.38 + 0.67 * order;
}

struct CheckpointSpiralPosition {
    float radius;
    float axisDistance;
    float turns;
    float shear;
    float twistPhase;
};

CheckpointSpiralPosition checkpointSpiralPosition(vec3 local) {
    vec2 plane = vec2(local.x, dot(local.yz, vec2(-checkpointAxis.z, checkpointAxis.y)));
    float turns = plane.x == 0.0 ? 0.25 * sign(plane.y) : atan(plane.y, plane.x) / checkpointFullTurn;
    // A field fixed to the frozen pose. Broad folds carry smaller ridges,
    // so neighbouring pieces tear away together instead of vibrating at random.
    vec3 bands = vec3(dot(local, vec3(5.3, 9.7, -3.1)),
                      dot(local, vec3(-8.2, 4.6, 7.8)),
                      dot(local, vec3(13.4, -18.1, 9.5)));
    vec3 ridges = sin(bands);
    float fold = dot(ridges, vec3(0.54, 0.33, 0.19));
    float shear = smoothstep(-0.48, 0.58, fold);
    // Stagger neighbouring folds in the frozen pose, including across UV seams.
    float twistPhase = dot(ridges, vec3(1.27, -1.42, 0.54)) + 3.8 * local.y;
    return CheckpointSpiralPosition(length(local), length(plane), turns, shear, twistPhase);
}

// Signed distance along the moving arm and attenuation at its ends.
// Both the broad fold and the short flicker use this same spiral.
vec2 checkpointBand(CheckpointSpiralPosition point, float travel, float width, float phase) {
    if (point.axisDistance <= 0.04 * width) return vec2(0.0);
    float pitch = 3.0 * width;
    // The next winding enters the centre as the previous one travels out.
    // There is no radial gate that can switch off the entire replica.
    float warp = 0.055 * sin(point.twistPhase - 2.0 * phase);
    float spiral = (point.radius - travel) / pitch - sign(phase) * point.turns + warp;
    float distanceToFront = (fract(spiral + 0.5) - 0.5) * pitch / width;
    if (abs(distanceToFront) >= 1.0) return vec2(0.0);
    float axisFade = smoothstep(0.04, 0.40, point.axisDistance / width);
    return vec2(distanceToFront, axisFade);
}

float checkpointWavePulse(vec2 band) {
    if (band.y <= 0.0) return 0.0;
    float distanceToFront = band.x;
    // Hold the crest longer without widening the outer limits of the wave.
    distanceToFront *= 0.58 + 0.42 * distanceToFront * distanceToFront;
    // Keep the signed sine profile on each arm, with a softened recoil.
    const float crestPhase = 0.29289322; // 1 - pow(0.25, 0.25)
    float phase = crestPhase + distanceToFront * (distanceToFront < 0.0 ? crestPhase : 1.0 - crestPhase);
    float shape = 1.0 - fract(phase);
    float squared = shape * shape;
    return sin(checkpointFullTurn * squared * squared) * smoothstep(0.0, 0.19, phase) * band.y;
}

float checkpointJoltPulse(vec2 band, float phase) {
    float front = abs(band.x + 0.10) / 0.44;
    if (band.y <= 0.0 || front >= 1.0) return 0.0;
    float beats = 0.52 + 0.33 * sin(11.0 * phase) + 0.15 * sin(5.0 * phase + 1.6);
    float envelope = 0.5 + 0.5 * cos(0.5 * checkpointFullTurn * front);
    return band.y * envelope * mix(0.15, 0.64, smoothstep(0.27, 0.79, beats));
}

vec3 checkpointJoltOffset(vec3 local, CheckpointSpiralPosition point, vec2 band, float phase, float amplitude) {
    float strength = amplitude * checkpointJoltPulse(band, phase);
    if (strength <= 0.0) return vec3(0.0);
    vec3 radial = local / max(0.001, point.radius);
    vec3 tangent = sign(phase) * cross(checkpointAxis, local) / max(0.001, point.axisDistance);
    return (0.65 * radial + 0.76 * tangent) * strength;
}

vec3 checkpointFlow(vec3 local, CheckpointSpiralPosition point, float phase) {
    vec3 radial = local / max(0.001, point.radius);
    vec3 tangent = sign(phase) * cross(checkpointAxis, local) / max(0.001, point.axisDistance);
    // Roll around the radial axis. Adjacent folds can curl in opposite
    // directions, with a shorter counter-twist inside the wider rotation.
    float roll = 2.15 * sin(point.twistPhase + 2.0 * phase)
               + 0.65 * sin(1.7 * point.twistPhase - 5.0 * phase);
    vec3 curl = tangent * cos(roll) + cross(radial, tangent) * sin(roll);
    float stretch = point.shear * (0.88 + 0.12 * cos(3.0 * phase - point.twistPhase));
    return radial * (0.40 + 0.79 * stretch) + curl * (0.24 + 2.84 * stretch);
}

struct CheckpointMotion {
    vec3 pull;
    vec3 jolt;
    float tear;
};

CheckpointMotion checkpointArm(vec3 local, CheckpointSpiralPosition point, vec4 wave, float phase) {
    vec2 band = checkpointBand(point, wave.x, wave.y, phase);
    if (band.y <= 0.0) return CheckpointMotion(vec3(0.0), vec3(0.0), 0.0);
    float pulse = checkpointWavePulse(band);
    vec3 pull = checkpointFlow(local, point, phase) * (pulse * wave.z);
    vec3 jolt = checkpointJoltOffset(local, point, band, phase, wave.z);
    // Recoil closes the fracture without emitting another set of splinters.
    return CheckpointMotion(pull, jolt, pulse > 0.0 ? length(pull) * point.shear : 0.0);
}

CheckpointMotion checkpointMotion(vec3 local, CheckpointSpiralPosition point, vec4 wave) {
    if (wave.z <= 0.0) return CheckpointMotion(vec3(0.0), vec3(0.0), 0.0);
    // Twist and flicker complete a full period over two pitches. The offset
    // keeps the sign unambiguous when the travel clock wraps to zero.
    float phase = 1.0 + checkpointFullTurn * wave.x / (6.0 * wave.y);
    if (wave.w >= 1.0) return checkpointArm(local, point, wave, phase);
    if (wave.w <= -1.0) return checkpointArm(local, point, wave, -phase);

    // Crossfade two travelling arms, not their angles. Interpolating the
    // angles would unwind the spiral into a ring halfway through a reversal.
    vec2 weights = normalize(vec2(1.0 + wave.w, 1.0 - wave.w));
    CheckpointMotion a = checkpointArm(local, point, wave, phase);
    CheckpointMotion b = checkpointArm(local, point, wave, -phase);
    return CheckpointMotion(a.pull * weights.x + b.pull * weights.y,
        a.jolt * weights.x + b.jolt * weights.y, a.tear * weights.x + b.tear * weights.y);
}

float checkpointTear(CheckpointMotion motion, float amplitude) {
    return min(1.90, motion.tear / max(amplitude, 0.001));
}

vec3 checkpointSpiralOffset(vec3 local, CheckpointSpiralPosition point, vec4 wave) {
    return checkpointMotion(local, point, wave).pull;
}

vec4 checkpointWaveSample(float radius, vec4 shape) {
    return vec4(radius, shape.x, shape.y * shape.z, shape.w);
}

// xyz is the position used by both the material and motion passes. The last
// component records the local tear before displacement for the material pass.
vec4 displaceCheckpointVertex(vec3 world, vec4 centerAndRadius, vec4 shape, vec2 timing) {
    vec3 local = world - centerAndRadius.xyz;
    vec4 wave = checkpointWaveSample(centerAndRadius.w, shape);
    CheckpointSpiralPosition point = checkpointSpiralPosition(local);
    CheckpointMotion motion = checkpointMotion(local, point, wave);
    return vec4(world + checkpointRipple(local, timing) + motion.pull + motion.jolt,
                checkpointTear(motion, shape.y));
}
#endif
