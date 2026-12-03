#version 450
#extension GL_GOOGLE_include_directive : require
#include "checkpoint_wave.glsl"

const int dustHistorySize = 32;

layout(set = 0, binding = 0) uniform Scene {
    mat4 view;
    mat4 projection;
    mat4 viewProjection;
    vec4 cameraPosition;
    layout(offset = 1280) mat4 lightVP[4];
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
layout(location = 3) out vec4 v2fLightProjPos;
layout(location = 4) flat out float v2fCoverage;

float particleRandom(uint index) {
    uint bits = index * 747796405u + 2891336453u;
    bits = ((bits >> ((bits >> 28u) + 4u)) ^ bits) * 277803737u;
    return float(((bits >> 22u) ^ bits) >> 8u) * (1.0 / 16777216.0);
}

vec3 birthOffset(vec3 local, float birth, vec4 currentWave) {
    CheckpointSpiralPosition point = checkpointSpiralPosition(local);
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

float emissionBoost(CheckpointSpiralPosition point, float birth) {
    // Use only samples at or before birth so a later wave cannot change a grain's spawn decision.
    int first = max(0, int(ceil((scene.dustTiming.w - birth) / scene.dustTiming.z - 0.0001)));
    float strength = 0.0;
    for (int i = first; i < dustHistorySize; ++i) {
        float sinceWave = birth - (scene.dustTiming.w - float(i) * scene.dustTiming.z);
        if (sinceWave >= 0.68) break;
        vec4 wave = scene.dustHistory[i];
        if (wave.z <= 0.0) continue;
        float spiral = abs(checkpointWavePulse(point, wave.x, wave.y, wave.w));
        float ring = checkpointRingPulse(point.radius, wave.x, wave.y, wave.w);
        float local = (spiral + ring) * wave.z;
        strength = max(strength, local * (1.0 - smoothstep(0.07, 0.68, sinceWave)));
    }
    return smoothstep(0.009, 0.074, strength);
}

vec3 accumulatedPush(vec3 localAnchor, CheckpointSpiralPosition point, vec3 normal, float birth, float lifetime) {
    vec3 shift = vec3(0.0);
    for (int i = 0; i < dustHistorySize; ++i) {
        float sampleTime = scene.dustTiming.w - float(i) * scene.dustTiming.z;
        if (sampleTime < birth) break;
        vec3 offset = checkpointSpiralOffset(localAnchor, point, scene.dustHistory[i]);
        if (offset == vec3(0.0)) continue;
        float normalOffset = dot(offset, normal);
        vec3 impulse = offset - min(normalOffset, 0.0) * normal + normal * (0.65 * length(offset));
        float proximity = 1.0 - smoothstep(0.28, 1.0, (sampleTime - birth) / lifetime);
        float coast = smoothstep(0.0, 0.28, scene.dustTiming.x - sampleTime);
        shift += impulse * (0.62 * proximity * coast);
    }
    float outward = dot(shift, normal);
    vec3 sideways = shift - normal * outward;
    return normal * min(outward, 0.62) + sideways * min(1.0, 0.31 / max(length(sideways), 0.001));
}

void main() {
    const vec2 corners[3] = vec2[3](vec2(-0.75, -0.52), vec2(0.75, -0.38), vec2(-0.10, 0.91));
    SurfaceParticle particle = particles[gl_InstanceIndex];
    vec3 center = scene.waveCenterAndRadius.xyz;
    vec3 a = particle.aAndSize.xyz;
    vec3 b = particle.bAndWeightB.xyz;
    vec3 c = particle.cAndWeightC.xyz;
    vec3 ab = b - a;
    vec3 ac = c - a;
    vec3 face = cross(ab, ac);
    if (dot(face, face) < 1e-14) {
        gl_Position = vec4(2.0, 0.0, 0.0, 1.0);
        return;
    }

    uint emitter = uint(gl_InstanceIndex) * 11u;
    bool ambient = particleRandom(emitter + 8u) < 0.22;
    float lifetime = ambient ? mix(1.26, 2.20, particleRandom(emitter))
        : mix(0.67, 1.23, particleRandom(emitter));
    float firstBirth = 0.42 * particleRandom(emitter + 1u);
    float period = lifetime + mix(0.045, 0.22, particleRandom(emitter + 2u));
    float emitterAge = scene.dustTiming.x - firstBirth;
    float generation = floor(emitterAge / period);
    float age = emitterAge - generation * period;
    if (emitterAge < 0.0 || age >= lifetime) {
        gl_Position = vec4(2.0, 0.0, 0.0, 1.0);
        return;
    }
    uint key = emitter + uint(generation) * 186407u + 3u;
    vec3 random = vec3(particleRandom(key), particleRandom(key + 1u), particleRandom(key + 2u));
    vec2 newPoint = vec2(random.x, 1.0 - random.x) * sqrt(random.y);
    vec2 weights = mix(vec2(particle.bAndWeightB.w, particle.cAndWeightC.w), newPoint, 0.16);
    vec3 localAnchor = a + ab * weights.x + ac * weights.y;
    CheckpointSpiralPosition point = checkpointSpiralPosition(localAnchor);
    float birth = scene.dustTiming.x - age;
    if (!ambient && particleRandom(key + 4u) >= emissionBoost(point, birth)) {
        gl_Position = vec4(2.0, 0.0, 0.0, 1.0);
        return;
    }
    vec3 normal = normalize(face);
    float abLength = length(ab);
    vec3 tangent = ab / abLength;
    vec3 bitangent = cross(normal, tangent);
    vec2 rate = mix(vec2(0.68, 0.86), vec2(1.75, 2.15), random.yz);
    vec2 phase = age * rate + 6.2831853 * random.xy;
    float modelScale = clamp(scene.dustTiming.y * 0.68, 0.68, 1.42);
    float progress = age / lifetime;
    float travel = 0.006 + modelScale * age * mix(0.15, 0.37, random.z);
    vec3 drift = normal * travel + smoothstep(0.0, 0.53, age) * modelScale
        * (tangent * (0.13 * sin(phase.x)) + bitangent * (0.11 * cos(phase.y)));
    vec3 push = accumulatedPush(localAnchor, point, normal, birth, lifetime);
    float fade = smoothstep(0.0, 0.10, age) * (1.0 - smoothstep(0.56, 1.0, progress));
    v2fCoverage = fade * (1.0 - smoothstep(0.62, 1.05, travel + dot(push, normal)));
    if (v2fCoverage <= 0.0) {
        gl_Position = vec4(2.0, 0.0, 0.0, 1.0);
        return;
    }

    vec4 currentWave = checkpointWaveSample(scene.waveCenterAndRadius.w, scene.waveShape);
    vec3 startOffset = birthOffset(a, birth, currentWave) * (1.0 - weights.x - weights.y)
        + birthOffset(b, birth, currentWave) * weights.x + birthOffset(c, birth, currentWave) * weights.y;
    vec3 grainCenter = localAnchor + startOffset + drift + push;
    // Sample the ring at the airborne grain's current position, once, in the
    // same frame as the mesh. The ring jolt is not kept as travel history.
    vec3 ringJolt = checkpointRingOffset(grainCenter, length(grainCenter), currentWave);
    float angle = random.z * 6.2831853 + age * mix(-2.0, 2.0, random.x);
    mat2 rotation = mat2(cos(angle), sin(angle), -sin(angle), cos(angle));
    float size = particle.aAndSize.w * mix(0.38, 0.93, random.y * random.y)
        * mix(1.0, 0.62, smoothstep(0.63, 1.0, progress));
    vec2 corner = rotation * corners[gl_VertexIndex] * size;
    float tilt = smoothstep(0.0, 0.48, age) * sin(phase.y + random.z * 6.2831853);
    vec3 grainBitangent = bitangent * cos(tilt) + normal * sin(tilt);
    v2fPos = center + grainCenter + ringJolt + tangent * corner.x + grainBitangent * corner.y;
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
    v2fLightProjPos = scene.lightVP[0] * world;
}
