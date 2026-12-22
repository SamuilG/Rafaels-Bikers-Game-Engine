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

layout(push_constant) uniform SurfaceDraw {
    mat4 transform;
    layout(offset = 108) uint drawFlags;
} pc;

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

const vec2 corners[3] = vec2[3](vec2(-0.75, -0.52), vec2(0.75, -0.38), vec2(-0.10, 0.91));

void drawFilament() {
    const vec2 quad[6] = vec2[6](vec2(-1,0), vec2(1,0), vec2(1,1),
                                vec2(-1,0), vec2(1,1), vec2(-1,1));
    vec2 p = quad[gl_VertexIndex % 6];
    bool lower = gl_VertexIndex >= 6;
    vec3 center = scene.waveCenterAndRadius.xyz;
    float radius = scene.dustTiming.y;
    vec3 head = center + pc.transform[0].xyz;
    vec3 floorPoint = center + (pc.transform[1].w > 0.0 ? pc.transform[1].xyz : vec3(0, -pc.transform[0].w, 0));
    vec3 from = lower ? head : head + vec3(0, 1.65 * radius, 0);
    vec3 to = lower ? floorPoint : head;
    vec3 side = cross(to - from, scene.cameraPosition.xyz - from);
    side = dot(side, side) > 1e-8 ? normalize(side) : transpose(mat3(scene.view))[0];
    v2fPos = mix(from, to, p.y) + side * p.x * radius * 0.058;
    v2fNormal = normalize(scene.cameraPosition.xyz - v2fPos);
    v2fTexCoord = p;
    v2fCheckpoint = vec4(lower ? 1.0 : 0.0, pc.transform[2].xy, 0.0);
    v2fCoverage = 1.0;
    gl_Position = scene.viewProjection * vec4(v2fPos, 1.0);
}

// Each triangle first catches the descending white edge at its own height.
// Its birth position, UV and final destination stay locked to the frozen pose.
void drawPlacementChip(SurfaceParticle particle, uint chip, vec3 ab, vec3 ac, vec3 normal) {
    uint key = uint(gl_InstanceIndex) * 151u + chip * 23u;
    vec3 seed = vec3(particleRandom(key), particleRandom(key + 1u), particleRandom(key + 2u));
    vec2 weights = vec2(particle.bAndWeightB.w, particle.cAndWeightC.w);
    vec2 other = vec2(seed.x, 1.0 - seed.x) * sqrt(seed.y);
    weights = mix(weights, other, chip == 0u ? 0.0 : 0.52);
    vec3 local = particle.aAndSize.xyz + ab * weights.x + ac * weights.y;
    float t = scene.dustTiming.x;
    float radius = scene.dustTiming.y;
    vec4 crown = pc.transform[0];
    float down = clamp((crown.y - local.y) / max(crown.y + crown.w, 0.01), 0.0, 1.0);
    vec2 strike = pc.transform[2].xy;
    float sweep = mix(strike.x, strike.y - 0.024, down) + 0.024 * seed.x;
    float arrival = checkpointArrival(checkpointAssemblyOrder(local, radius)) + (seed.x - 0.5) * 0.20;
    float form = smoothstep(sweep - 0.025, sweep + 0.043, t);
    float settle = smoothstep(arrival - 0.18, arrival + 0.53, t);
    if (form <= 0.0 || settle >= 1.0) return;

    // Disturb the silhouette sideways. Each patch shears into a fan of
    // reflections, then slows into the same rolling surface as the mesh.
    float release = smoothstep(sweep + 0.065, 0.97 + 0.14 * seed.x, t);
    float gather = smoothstep(1.00 + 0.12 * seed.z, arrival + 0.29, t);
    float spread = release * (1.0 - gather);
    float angle = checkpointFullTurn * seed.y;
    vec3 phase = checkpointRipplePhase(local / radius, t);
    float swell = sin(phase.x);
    float eddy = 0.78 * release + 0.38 * swell + 0.26 * sin(phase.y);
    vec2 radial = local.xz / radius;
    radial += vec2(cos(angle), sin(angle)) * (0.08 + 0.48 * seed.x);
    radial /= max(0.02, length(radial));
    vec2 flow = mat2(cos(eddy), sin(eddy), -sin(eddy), cos(eddy)) * radial;
    // A sparse fringe travels farther. Keep most of the surface together
    // so the rider can be read through the turbulent parts of the image.
    float fringe = smoothstep(0.66, 0.96, seed.z);
    float reach = 0.06 + 0.18 * seed.z + 1.07 * fringe;
    vec3 pos = local + checkpointRipple(local, scene.dustTiming.xy);
    pos.xz += spread * (radius * reach * flow - 0.56 * fringe * local.xz);
    pos.y += spread * radius * (0.034 + 0.064 * cos(phase.x + seed.x) + 0.045 * sin(angle));
    pos.y = max(pos.y, min(local.y, -crown.w + 0.013 * radius));
    if (scene.waveShape.z > 0.0) {
        vec4 wave = checkpointWaveSample(scene.waveCenterAndRadius.w, scene.waveShape);
        CheckpointMotion motion = checkpointMotion(local, checkpointSpiralPosition(local), wave);
        pos += gather * (motion.pull + motion.jolt);
    }

    vec3 right = transpose(mat3(scene.view))[0];
    vec3 up = transpose(mat3(scene.view))[1];
    // Keep slivers aligned with the surface until they have faded away.
    float streak = smoothstep(sweep + 0.05, sweep + 0.38, t);
    float spin = mix(angle - 3.14, 0.10 * swell + 0.055 * sin(phase.z), streak);
    vec2 aspect = mix(vec2(1.0, 0.48 + 0.48 * seed.z), vec2(2.05 + seed.z, 0.26), streak);
    vec2 corner = mat2(cos(spin), sin(spin), -sin(spin), cos(spin)) *
                  (corners[gl_VertexIndex % 3] * aspect);
    float size = particle.aAndSize.w * mix(0.75, 1.62, fract(3.0 * seed.x)) * mix(1.0, 0.70, streak);
    size *= sqrt(form * (1.0 - settle));
    vec3 world = scene.waveCenterAndRadius.xyz + pos;
    v2fPos = world + size * (right * corner.x + up * corner.y);
    v2fNormal = dot(scene.cameraPosition.xyz - world, normal) < 0.0 ? -normal : normal;
    v2fTexCoord = particle.uvA + (particle.uvB - particle.uvA) * weights.x
        + (particle.uvC - particle.uvA) * weights.y + corner * 0.004;

    // Interpolate barycentric coordinates for a true per-triangle hairline.
    float scan = 1.0 - smoothstep(0.025, 0.20, abs(t - sweep - 0.055));
    float glint = smoothstep(0.34, 0.97, 0.68 * cos(phase.x) + 0.32 * sin(phase.y + seed.y));
    float rim = 0.24 + 2.62 * scan + streak * (0.29 + 1.60 * glint + 0.45 * pow(seed.y, 4.0));
    v2fCheckpoint = vec4(vec3(0), rim);
    v2fCheckpoint[gl_VertexIndex % 3] = 1.0;
    v2fCoverage = form * (1.0 - settle);
    gl_Position = scene.viewProjection * vec4(v2fPos, 1.0);
}

void main() {
    if ((pc.drawFlags & checkpointMarkerDrawBit) != 0u) {
        drawFilament();
        return;
    }
    // The first three chips detach together. The rest form a continuous
    // spray carried by the moving edge, only while the local fold is open.
    uint chip = uint(gl_VertexIndex) / 3u;
    uint emitter = uint(gl_InstanceIndex) * 11u;
    bool splinter = chip >= 3u;
    bool ambient = particleRandom(emitter + 8u) < 0.14;
    gl_Position = vec4(2.0, 0.0, 0.0, 1.0);
    if (chip < 12u && (scene.waveShape.z <= 0.0 || (ambient && chip != 0u))) return;
    SurfaceParticle particle = particles[gl_InstanceIndex];
    vec3 center = scene.waveCenterAndRadius.xyz;
    vec3 a = particle.aAndSize.xyz;
    vec3 b = particle.bAndWeightB.xyz;
    vec3 c = particle.cAndWeightC.xyz;
    vec3 ab = b - a;
    vec3 ac = c - a;
    vec3 face = cross(ab, ac);
    if (dot(face, face) < 1e-14) return;
    if (chip >= 12u) {
        drawPlacementChip(particle, chip - 12u, ab, ac, normalize(face));
        return;
    }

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
    v2fCoverage = scene.waveShape.z * fade * edge * (1.0 - smoothstep(0.74, 1.22, length(drift + push)));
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
