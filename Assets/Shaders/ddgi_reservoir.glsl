#define DDGI_RESTIR
#include "ddgi_common.glsl"
#include "ddgi_emitters.glsl"
#include "ddgi_receivers.glsl"
#include "ddgi_load_receiver.glsl"

layout(local_size_x = 8, local_size_y = 8) in;
layout(std430, set = 0, binding = 2) buffer ReceiverData { uvec4 receivers[]; };
// In each half: world position + normal, light + M + W + reciprocal depth,
// then the temporally filtered result. Spatial resampling never modifies the
// first two planes, so a dispatch cannot read its own spatial feedback.
layout(buffer_reference, std430, buffer_reference_align = 16) buffer History { uvec4 data[]; };

uint hash32(uint x) {
    x ^= x >> 16u; x *= 0x7feb352du;
    x ^= x >> 15u; x *= 0x846ca68bu;
    return x ^ (x >> 16u);
}

float random01(inout uint seed) {
    seed = seed * 1664525u + 1013904223u;
    return float(seed >> 8u) * (1.0 / 16777216.0);
}

struct Reservoir {
    uint light;
    uint count;
    float weightSum;
    float selectedTarget;
};

float target(vec3 c) {
    return dot(c, vec3(.299, .587, .114));
}

#ifdef DDGI_RESTIR_V2
// Mesh addresses are in 8-byte units in a uint32-sized Vulkan storage
// range. The top bit distinguishes an index into the dense local array.
const uint kLocalLight = 0x80000000u;
bool unifiedDi() { return (grid.revision.y & 512u) != 0u; }

vec3 diContribution(uint id, vec3 origin, vec3 n, out vec3 dir, out float dist, out float radius) {
    if ((id & kLocalLight) == 0u) {
        vec3 value = emitterContribution(id,origin,n,dir,dist,radius);
        return unifiedDi() ? value * grid.settings.x : value;
    }
    uint index = id & ~kLocalLight;
    if (index >= grid.work.w) return vec3(0);
    DdgiLight lamp = grid.lights[index];
    vec3 delta = lamp.position.xyz - origin;
    float d2 = dot(delta,delta);
    float range = lamp.direction.w;
    if (d2 < 1e-6 || d2 >= range*range) return vec3(0);
    float invD = inversesqrt(d2);
    dir = delta * invD;
    dist = d2 * invD;
    radius = 0.0;
    float falloff = max(1.0 - dist/range, 0.0);
    // Same range, cone and intensity convention as the scene light loop.
    // The composite applies albedo and (1-F0), so divide by pi only here.
    float factor = max(dot(n,dir),0.0) * falloff * falloff * .318309886;
    if (lamp.position.w == 2.0)
        factor *= clamp((dot(-dir,lamp.direction.xyz) - lamp.params.y) /
                        max(lamp.params.x-lamp.params.y,1e-5),0.0,1.0);
    return lamp.color.rgb * (lamp.color.a * factor);
}
#endif

float evaluate(uint id, vec3 origin, vec3 n) {
    vec3 dir;
    float dist, radius;
#ifdef DDGI_RESTIR_V2
    return target(diContribution(id, origin, n, dir, dist, radius));
#else
    return target(emitterContribution(id, origin, n, dir, dist, radius));
#endif
}

void stream(inout Reservoir r, uint id, float p, float weight, uint m, inout uint seed) {
    // Zero-contribution proposals still belong to the original population.
    r.count += m;
    r.weightSum += weight;
    if (random01(seed) * r.weightSum < weight) {
        r.light = id;
        r.selectedTarget = p;
    }
}

float normalization(Reservoir r) {
    return r.light != 0u ? r.weightSum / max(1e-12, float(r.count) * r.selectedTarget) : 0.0;
}

// Resample a source reservoir at the new receiver, using the source
// normalization and capped multiplicity. Visibility always uses today's TLAS.
void mergeSample(inout Reservoir r, uvec4 src, uint limit, vec3 origin, vec3 n, inout uint seed) {
    uint m = min(src.y, limit);
    if (m == 0u) return;
    float p = src.x == 0u ? 0.0 : evaluate(src.x, origin, n);
    stream(r, src.x, p, p * uintBitsToFloat(src.z) * float(m), m, seed);
}

bool compatible(uvec4 surface, vec3 pos, vec3 n, float maxDistance) {
    if (surface.w == 0u || dot(unpackSnorm4x8(surface.w).xyz, n) < .94) return false;
    vec3 delta = pos - uintBitsToFloat(surface.xyz);
    return dot(delta,delta) <= maxDistance*maxDistance &&
        abs(dot(n, delta)) < min(.10, .018 + .12*maxDistance);
}

#ifdef DDGI_RESTIR_V2
// Per-invocation reprojection confidence. A failed lookup leaves both zero.
vec2 confidence = vec2(0);
#endif

// Interpolate only the filtered radiance. A reservoir contains a discrete
// light address, so take it from the most relevant compatible receiver.
int reproject(History h, uint base, vec3 pos, vec3 n, ivec2 size, int stepSize, inout uvec4 filtered) {
    vec4 clip = grid.diPreviousVP * vec4(pos, 1);
    if (clip.w <= 0.0 || clip.z < 0.0 || clip.z > clip.w || any(greaterThan(abs(clip.xy), vec2(clip.w)))) return -1;
    vec2 pixel = (clip.xy/clip.w * .5 + .5) * vec2(size) - .5;
    ReceiverRows prev = receiverLattice(float(size.y), stepSize, grid.diRows.x, grid.diRows.y);
    float row = receiverIndexY(prev, pixel.y);
    float tolerance = clamp(.016 * distance(pos, grid.eye.xyz), .06, .55);
    float best = 0.0, total = 0.0;
    int selected = -1;
    vec4 sum = vec4(0);
    for (int j=0; j<2; ++j) {
        int y = int(floor(row)) + j;
        if (y<0 || y*stepSize>=size.y) continue;
        int sx = receiverStepX(prev, y, stepSize);
        float col = (pixel.x - float(sx/2)) / float(sx);
        for (int i=0; i<2; ++i) {
            int x = int(floor(col)) + i;
            if (x<0 || x*sx>=size.x) continue;
            float w = (1.0-abs(float(j)-fract(row))) * (1.0-abs(float(i)-fract(col)));
            int slot = y*int(pc.flags.w)+x;
            if (w<.002 || !compatible(h.data[base+uint(slot)],pos,n,tolerance)) continue;
#ifdef DDGI_RESTIR_V2
            if (stableDi && grid.work.y != 0u) {
                vec3 prevN = normalize(unpackSnorm4x8(h.data[base+uint(slot)].w).xyz);
                addGlossHistory(uint(slot),w,dot(n,prevN),normalize(grid.eye.xyz-pos));
            }
#endif
            uvec4 previous = h.data[base + 2u*grid.diCells + uint(slot)];
            if (w>best) {
                selected = slot;
                best = w;
                filtered.zw = previous.zw;
            }
            sum += w * readIrradiance(previous.xy);
            total += w;
        }
    }
    if (total < .12) return -1;
    vec4 value = sum/total;
    // Repeatedly filtering across partially covered surfaces smears light
    // under motion. Restrict color history independently from candidate M.
#ifdef DDGI_RESTIR_V2
    // Bilinear subpixel coverage on a plane is not a disocclusion. Track
    // total coverage separately from the score of the single winning ID.
    float coverage = smoothstep(.25, .95, total);
    // Measure displacement, not the fractional part of a lattice index.
    // An integral-cell pan also moves, while subpixel jitter is expected.
    ivec2 cell = ivec2(gl_GlobalInvocationID.xy);
    ReceiverRows now = receiverRows(float(size.y),stepSize);
    int sx = receiverStepX(now,cell.y,stepSize);
    vec2 current = vec2(min(cell.x*sx+sx/2,size.x-1),
                        clamp(receiverPixelY(now,float(cell.y)),0.0,float(size.y-1)));
    vec2 motion = abs(current-pixel);
    float stable = 1.0-smoothstep(1.0,2.5,max(motion.x,motion.y));
    float limit = mix(3.0, 32.0, stable);
    limit = mix(limit, mix(mix(1.0, 12.0, coverage), 32.0, stable), grid.diTuning.w);
    confidence = vec2(coverage, stable);
    filtered.xy = packIrradiance(value.rgb, min(value.a, limit));
#else
    filtered.xy = packIrradiance(value.rgb, min(value.a, mix(3.0,32.0,smoothstep(.85,1.0,best))));
#endif
    return selected;
}

void generate(History h, uint base, uint prev, uint idx, ivec2 cell, ivec2 size, ReceiverRows rows,
              int sx, int stepSize, uint seed);
void shade(History h, uint base, uint idx, ivec2 cell, ivec2 size, ReceiverRows rows, int stepSize, uint seed);

void main() {
    ivec2 size = textureSize(depthMap, 0);
    ivec2 cell = ivec2(gl_GlobalInvocationID.xy);
    int stepSize = int(pc.flags.z);
    ReceiverRows rows = receiverRows(float(size.y), stepSize);
    int sx = receiverStepX(rows, cell.y, stepSize);
    if (cell.y * stepSize >= size.y || cell.x >= int(pc.flags.w)) return;
    uint idx = uint(cell.y)*pc.flags.w + uint(cell.x);
    uint base = (grid.diOptions.w & 1u) * 3u * grid.diCells;
    uint prev = 3u * grid.diCells - base;
    uint seed = hash32(idx ^ (grid.diOptions.w * 0x9e3779b9u));
    History h = History(grid.diBuffer);
    // A previous jittered horizon can round to a different row. Mark
    // unused half-width slots invalid rather than exposing stale IDs.
    if (cell.x * sx >= size.x) {
        if (pc.flags.y == 2u) h.data[base+idx] = uvec4(0);
        return;
    }
    if (pc.flags.y == 2u)
        generate(h,base,prev,idx,cell,size,rows,sx,stepSize,seed);
    else
        shade(h,base,idx,cell,size,rows,stepSize,hash32(seed));
}
