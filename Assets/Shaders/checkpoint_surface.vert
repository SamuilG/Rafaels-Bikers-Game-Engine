#version 450
#extension GL_GOOGLE_include_directive : require
#include "checkpoint_wave.glsl"

const int dustHistorySize = 32;

layout(set = 0, binding = 0) uniform Scene {
    mat4 view;
    mat4 projection;
    mat4 viewProjection;
    vec4 cameraPosition;
    layout(offset = 1632) vec4 waveCenterAndRadius;
    vec4 waveShape;
    vec4 dustTiming;
    vec4 dustHistory[dustHistorySize];
} scene;

struct SurfaceParticle {
    vec4 aAndSize;
    vec4 bAndWeightB;
    vec4 cAndWeightC;
    vec2 uvA;
    vec2 uvB;
    vec2 uvC;
    uint materialIndex;
    uint padding;
};
layout(std430, set = 2, binding = 0) readonly buffer Particles { SurfaceParticle particles[]; };

layout(location = 0) out vec2 v2fTexCoord;
layout(location = 1) out vec3 v2fNormal;
layout(location = 2) out vec3 v2fPos;
layout(location = 3) out vec4 v2fCheckpoint;
layout(location = 4) flat out float v2fCoverage;

float particleRandom(uint index) {
    uint bits = index * 747796405u + 2891336453u;
    bits = ((bits >> ((bits >> 28u) + 4u)) ^ bits) * 277803737u;
    return float(((bits >> 22u) ^ bits) >> 8u) * (1.0 / 16777216.0);
}

vec3 birthOffset(vec3 local, float birth, vec4 currentWave) {
    CheckpointSpiralPosition point = checkpointSpiralPosition(local);
    if (birth >= scene.dustTiming.x) return checkpointSpiralOffset(local, point, currentWave);
    float sampleIndex = (scene.dustTiming.w - birth) / scene.dustTiming.z;
    if (sampleIndex <= 0.0) {
        vec3 now = checkpointSpiralOffset(local, point, currentWave);
        float blend = (birth - scene.dustTiming.w) / max(scene.dustTiming.x - scene.dustTiming.w, 0.0001);
        return mix(checkpointSpiralOffset(local, point, scene.dustHistory[0]), now, clamp(blend, 0.0, 1.0));
    }
    int index = min(int(sampleIndex), dustHistorySize - 2);
    return mix(checkpointSpiralOffset(local, point, scene.dustHistory[index]),
        checkpointSpiralOffset(local, point, scene.dustHistory[index + 1]), clamp(sampleIndex - float(index), 0.0, 1.0));
}

// Keep the strongest recent pull, so chips released just behind the crest
// continue along the same fold even after the surface has snapped back.
float emissionBoost(vec3 anchor, CheckpointSpiralPosition point, float birth, out vec3 pull) {
    // Use only samples at or before birth so a later wave cannot change a grain's spawn decision.
    int first = max(0, int(ceil((scene.dustTiming.w - birth) / scene.dustTiming.z - 0.0001)));
    float strength = 0.0;
    pull = vec3(0.0);
    for (int i = first; i < dustHistorySize; ++i) {
        float sinceWave = birth - (scene.dustTiming.w - float(i) * scene.dustTiming.z);
        if (sinceWave >= 0.48) break;
        vec4 wave = scene.dustHistory[i];
        if (wave.z <= 0.0) continue;
        CheckpointMotion motion = checkpointMotion(anchor, point, wave);
        float recovery = 1.0 - smoothstep(0.07, 0.48, sinceWave);
        float energy = (length(motion.pull) + length(motion.jolt)) * recovery;
        if (energy > strength) {
            strength = energy;
            pull = motion.pull * recovery;
        }
    }
    return smoothstep(0.012, 0.092, strength);
}

vec3 accumulatedPush(vec3 localAnchor, CheckpointSpiralPosition point, vec3 normal, float birth, float lifetime) {
    vec3 shift = vec3(0.0);
    for (int i = 0; i < dustHistorySize; ++i) {
        float sampleTime = scene.dustTiming.w - float(i) * scene.dustTiming.z;
        if (sampleTime < birth) break;
        vec3 offset = checkpointSpiralOffset(localAnchor, point, scene.dustHistory[i]);
        if (offset == vec3(0.0)) continue;
        // Keep the signed 3D pull. A small normal bias clears the surface
        // without turning a sideways tear into an outward explosion.
        vec3 impulse = offset + normal * (0.12 * length(offset));
        float proximity = 1.0 - smoothstep(0.28, 1.0, (sampleTime - birth) / lifetime);
        float coast = smoothstep(0.0, 0.21, scene.dustTiming.x - sampleTime);
        shift += impulse * (0.30 * proximity * coast);
    }
    return shift * min(1.0, 0.52 / max(length(shift), 0.001));
}

void main() {
    const vec2 corners[3] = vec2[3](vec2(-0.75, -0.52), vec2(0.75, -0.38), vec2(-0.10, 0.91));
    // The first three chips detach together. The rest form a continuous
    // spray carried by the moving edge, only while the local fold is open.
    uint chip = uint(gl_VertexIndex) / 3u;
    uint emitter = uint(gl_InstanceIndex) * 11u;
    bool splinter = chip >= 3u;
    bool ambient = particleRandom(emitter + 8u) < 0.14;
    gl_Position = vec4(2.0, 0.0, 0.0, 1.0);
    if (ambient && chip != 0u) return;
    if (splinter && scene.waveShape.z <= 0.0) return;
    SurfaceParticle particle = particles[gl_InstanceIndex];
    vec3 center = scene.waveCenterAndRadius.xyz;
    vec3 a = particle.aAndSize.xyz;
    vec3 b = particle.bAndWeightB.xyz;
    vec3 c = particle.cAndWeightC.xyz;
    vec3 ab = b - a;
    vec3 ac = c - a;
    vec3 face = cross(ab, ac);
    if (dot(face, face) < 1e-14) return;

    float lifetime = ambient ? mix(1.26, 2.20, particleRandom(emitter))
        : mix(0.67, 1.23, particleRandom(emitter));
    uint groupKey = emitter + 3u;
    float age;
    if (splinter) {
        // Independent lifetimes keep the particles moving through the crest
        // instead of holding a fixed set of offsets for the whole sweep.
        uint stream = groupKey + 17389u * chip;
        lifetime = mix(0.18, 0.38, particleRandom(stream + 6u));
        float cycle = scene.dustTiming.x / lifetime + particleRandom(stream + 3u);
        age = fract(cycle) * lifetime;
        groupKey += uint(floor(cycle)) * 186407u;
    } else {
        float firstBirth = 0.42 * particleRandom(emitter + 1u);
        float period = lifetime + mix(0.045, 0.22, particleRandom(emitter + 2u));
        float emitterAge = scene.dustTiming.x - firstBirth;
        float generation = floor(emitterAge / period);
        age = emitterAge - generation * period;
        if (emitterAge < 0.0 || age >= lifetime) return;
        groupKey += uint(generation) * 186407u;
    }
    uint key = groupKey + 17389u * chip;
    float u = particleRandom(key);
    vec2 newPoint = vec2(u, 1.0 - u) * sqrt(particleRandom(key + 1u));
    vec2 weights = mix(vec2(particle.bAndWeightB.w, particle.cAndWeightC.w), newPoint, 0.16);
    vec3 localAnchor = a + ab * weights.x + ac * weights.y;
    CheckpointSpiralPosition point = checkpointSpiralPosition(localAnchor);
    float birth = splinter ? scene.dustTiming.x : scene.dustTiming.x - age;
    vec4 currentWave = checkpointWaveSample(scene.waveCenterAndRadius.w, scene.waveShape);
    vec3 pull = vec3(0.0);
    float edge = 1.0;
    if (splinter) {
        // Only the detached group persists after the fold closes.
        float shear = checkpointTear(checkpointMotion(localAnchor, point, currentWave), scene.waveShape.y);
        edge = smoothstep(checkpointTearThreshold, 0.62, shear);
        if (edge <= 0.0) return;
    } else if (!ambient) {
        float boost = emissionBoost(localAnchor, point, birth, pull);
        if (particleRandom(groupKey + 4u) >= boost) return;
    }
    vec3 startOffset = birthOffset(a, birth, currentWave) * (1.0 - weights.x - weights.y)
        + birthOffset(b, birth, currentWave) * weights.x + birthOffset(c, birth, currentWave) * weights.y;
    float progress = age / lifetime;
    float fade = smoothstep(0.0, 0.08, progress) * (1.0 - smoothstep(0.56, 1.0, progress));
    if (splinter) pull = startOffset;
    vec3 random = vec3(u, particleRandom(key + 1u), particleRandom(key + 2u));
    vec3 normal = normalize(face);
    float abLength = length(ab);
    vec3 tangent = ab / abLength;
    vec3 bitangent = cross(normal, tangent);
    vec2 rate = mix(vec2(0.68, 0.86), vec2(1.75, 2.15), random.yz);
    vec2 phase = (splinter ? scene.dustTiming.x : age) * rate + checkpointFullTurn * random.xy;
    float modelScale = clamp(scene.dustTiming.y * 0.68, 0.68, 1.42);
    float release = 1.0 - pow(1.0 - progress, splinter ? 1.6 : 3.4);
    float travel = 0.006 + modelScale * (ambient ? age * mix(0.12, 0.28, random.z)
        : release * mix(0.015, 0.080, random.z));
    vec3 flutter = tangent * sin(phase.x) + bitangent * cos(phase.y);
    float spread = ambient ? 0.10 : mix(0.025, 0.077, random.z);
    vec3 drift = normal * travel + release * modelScale * spread * flutter;
    // Projected triangle motion forms the stream axis. Limit distance, not
    // individual components, so even a steep twist keeps its direction.
    vec3 flight = pull * mix(0.58, 1.68, random.x);
    drift += release * flight * min(1.0, 0.54 * modelScale / max(length(flight), 0.001));
    vec3 push = splinter ? vec3(0.0) : accumulatedPush(localAnchor, point, normal, birth, lifetime);
    v2fCoverage = fade * edge * (1.0 - smoothstep(0.74, 1.22, length(drift + push)));
    if (v2fCoverage <= 0.0) return;

    vec3 grainCenter = localAnchor + startOffset + drift + push;
    // Apply the travelling jolt once at the grain's current location.
    CheckpointSpiralPosition grain = checkpointSpiralPosition(grainCenter);
    vec3 jolt = checkpointMotion(grainCenter, grain, currentWave).jolt;
    float angle = random.z * 6.2831853 + age * mix(-2.0, 2.0, random.x);
    mat2 rotation = mat2(cos(angle), sin(angle), -sin(angle), cos(angle));
    float scale = splinter ? mix(0.20, 0.57, random.y) : mix(0.29, 0.81, random.y * random.y);
    if (ambient) scale = mix(0.20, 0.50, random.y);
    float size = particle.aAndSize.w * scale * mix(1.0, 0.40, smoothstep(0.61, 1.0, progress));
    vec2 aspect = vec2(1.0, mix(0.38, 1.10, random.x));
    vec2 corner = rotation * (corners[gl_VertexIndex % 3] * aspect) * size;
    float tilt = release * 1.36 * sin(phase.y + random.z * 6.2831853);
    vec3 grainBitangent = bitangent * cos(tilt) + normal * sin(tilt);
    v2fPos = center + grainCenter + jolt + tangent * corner.x + grainBitangent * corner.y;
    vec3 grainNormal = cross(tangent, grainBitangent);
    v2fNormal = dot(grainNormal, scene.cameraPosition.xyz - v2fPos) < 0.0 ? -grainNormal : grainNormal;

    // Project the corners into the source face's UV basis. Limit extrapolation
    // on narrow faces to keep sampling the same local patch of the material.
    vec2 uvB = particle.uvB - particle.uvA;
    vec2 uvC = particle.uvC - particle.uvA;
    vec2 uvDx = uvB / abLength;
    vec2 uvDy = (uvC - dot(ac, tangent) * uvDx) / dot(ac, bitangent);
    if (abs(uvDx.y) + abs(uvDy.y) < 1e-6) {
        uvDx = vec2(0.01, 0.0);
        uvDy = vec2(0.0, 0.01);
    }
    float uvScale = min(1.0, 0.08 / max(size * (length(uvDx) + length(uvDy)), 1e-6));
    v2fTexCoord = particle.uvA + uvB * weights.x + uvC * weights.y
        + (uvDx * corner.x + uvDy * corner.y) * uvScale;

    vec4 world = vec4(v2fPos, 1.0);
    gl_Position = scene.viewProjection * world;
    v2fCheckpoint = vec4(0.0);
}
