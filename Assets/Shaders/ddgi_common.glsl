#include "sky_clouds.glsl"

#ifndef DDGI_PROBE_SET
#define DDGI_PROBE_SET 0
#endif

// Shared std140 layout with DdgiRenderer.cpp. All positions and directions are world space.
struct DdgiLight { vec4 position, color, direction, params; };
layout(std140, set = DDGI_PROBE_SET, binding = 6) uniform DdgiFrame {
    vec4 origin;       // first probe, maximum trace distance
    vec4 spacing;      // world units, radiance clamp
    uvec4 counts;      // X/Y/Z, rays per probe
    uvec4 work;        // cursor, stride (0 = explicit list), sweep, lights
    vec4 settings;     // history weight, bias, visibility exponent, intensity
    vec4 environment;
    vec4 tint;
    vec4 basis;        // cosine and sine of grid yaw, boundary margin, local spacing cap (0 = disabled)
    vec4 feedback;     // bounce gain, clearance in cells, relocation, classification
    uvec4 revision;    // placement revision, change flags, fixed layer budget, cells per layer
    vec4 fine;         // first near probe in grid space, relative spacing (zero disables)
    ivec4 ring;        // positive ring offset xyz, measure convergence
    ivec4 shift;       // movement xyz, rapid relighting phase (3 to 1)
    vec4 blendCenter;  // sub-cell displacement xyz, horizontal crossfade width in cells
    DdgiLight lights[16];
    uvec4 workList[256]; // near slots in cyclic mode, both layers in local mode
    vec4 sky;          // takeover fraction, intensity, source clamp, scene trace distance
    vec4 eye;          // camera position, receiver view bias in probe cells
    AtmosphereData atmosphere;
    uvec2 cutouts;
    uint skinMask;     // Bits 1/3/5 for animated primary/solid/masked, 8..31 first skinned instance.
    float skinResponse;
    mat4 diPreviousVP;
    vec4 diRows;      // Previous horizon, radius, local share. Borrowed for DDGI secondary emitters.
#ifdef DDGI_RESTIR
    uvec4 diOptions;  // Candidates, max history, spatial taps, frame ID
    uvec2 diBuffer;
    uint diCells;
    uint diHistory;
#ifdef DDGI_RESTIR_V2
    vec4 diTuning; // Min candidates, adaptive flag, estimator correction, motion recovery
#endif
#endif
} grid;

// The sign of the checked placement revision identifies dormant probes.
// An untouched entry is zero, including before the first full update sweep.
struct ProbePlacement { vec3 offset; int generation; };
#if defined(DDGI_PLACEMENT) || defined(DDGI_SKY_WRITE)
layout(std430, set=DDGI_PROBE_SET, binding=17) buffer PlacementData {
#else
layout(std430, set=DDGI_PROBE_SET, binding=17) readonly buffer PlacementData {
#endif
    uvec4 stats;       // relocated, inactive, primary rays, placement rays
    // Two words per placement, optional sky history and filtered sky, then
    // one word per surveyed cell and optional sky ray scratch.
    uvec2 words[];
};
vec3 probeOffset(uint id) { return uintBitsToFloat(uvec3(words[id*2u], words[id*2u+1u].x)); }
int probeGeneration(uint id) { return int(words[id*2u+1u].y); }
float probeState(uint id) { return sign(float(probeGeneration(id))); }
#ifdef DDGI_PLACEMENT
void placeProbe(uint id, vec3 offset, int generation) {
    words[id*2u] = floatBitsToUint(offset.xy);
    words[id*2u+1u] = uvec2(floatBitsToUint(offset.z), uint(generation));
}
#endif

uint gridSize() { return grid.revision.w; }
bool traceSky() { return grid.sky.x > 0.0; }
bool unifiedLighting() { return (grid.revision.y & 32u) != 0u; }
bool rtgiCache() { return (grid.revision.y & 64u) != 0u; }
// During the first sweep after a hot swap, a neighbor can still hold the old sky.
bool refreshSky() { return (grid.revision.y & 4u) != 0u; }
bool refreshLocal() { return refreshSky() && grid.sky.x < 1.0; }
uint probeCount() { return gridSize() * (grid.fine.w > 0.0 ? 2u : 1u); }
uint skyHistory(uint address) { return 2u * probeCount() + address; }
uint skyFiltered(uint address) { return 66u * probeCount() + address; }
bool fineProbe(uint id) { return id >= gridSize(); }
bool largeScene() { return grid.basis.w > 0.0; }
uint surveyBase() { return (traceSky() ? 130u : 2u) * probeCount(); }
bool surveyedLayer(bool detail) { return rtgiCache() || (largeScene() && detail); }
uint planeIndex(uint id) { return surveyBase() + (rtgiCache() ? id : id - gridSize()); }
uint skyRay(uint index) {
    uint surveys = rtgiCache() ? probeCount() : (largeScene() ? gridSize() : 0u);
    return surveyBase() + surveys + index;
}
vec3 levelSpacing(bool detail) {
    if (!detail) return grid.spacing.xyz;
    vec3 base = largeScene() ? min(grid.spacing.xyz, vec3(grid.basis.w)) : grid.spacing.xyz;
    return base * grid.fine.w;
}
vec3 probeSpacing(uint id) { return levelSpacing(fineProbe(id)); }

// Same packing as ddgi::LocalQueue. Every pass uses the same physical ID.
const uint DDGI_CHECK = 1u << 23u;
const uint DDGI_LOCAL = 1u << 24u;
const uint DDGI_PRIORITY = 1u << 25u;
const uint DDGI_SKIN = 1u << 26u;
const uint DDGI_SKIN_SURFACE = 1u << 27u;
const uint DDGI_RIGID = 1u << 28u;
const uint DDGI_LIGHT = 1u << 29u;
bool localSchedule() { return grid.work.y == 0u; }
uint updateTask(uint slot) {
    return grid.workList[slot >> 2u][slot & 3u];
}

uint updatedProbe(uint slot) {
    if (localSchedule() || slot >= grid.revision.z) return updateTask(slot) & 0xffffu;
    return ((grid.work.x + slot) * grid.work.y) % gridSize();
}

// The atlas is stationary in memory. Scrolling changes logical coordinates
// and only the newly exposed slabs need to be invalidated.
uvec3 probeCoord(uint id) {
    bool detail = fineProbe(id);
    if (detail) id -= gridSize();
    uint row = id / grid.counts.x;
    uvec3 c = uvec3(id % grid.counts.x, row % grid.counts.y, row / grid.counts.y);
    if (detail) c = (c + grid.counts.xyz - uvec3(grid.ring.xyz)) % grid.counts.xyz;
    return c;
}
uint probeIndex(uvec3 c, bool detail) {
    if (detail) {
        c += uvec3(grid.ring.xyz);
        c = mix(c, c - grid.counts.xyz, greaterThanEqual(c, grid.counts.xyz));
    }
    return (detail ? gridSize() : 0u) + c.x + grid.counts.x * (c.y + grid.counts.y * c.z);
}

vec3 gridVector(vec3 p) {
    return vec3(dot(p.xz, grid.basis.xy), p.y, dot(p.xz, vec2(-grid.basis.y, grid.basis.x)));
}

const float kPlaneScale = 512.0;
const float kPlaneFade = 0.018; // in cells

// Each surveyed axis has a signed pair of 10-bit distances in units
// of 1/512 cell. Zero means unconfirmed.
vec3 planeMargins(uint id, vec3 delta, vec3 spacing) {
    uvec2 planes = words[planeIndex(id)];
    if ((planes.x | planes.y) == 0u) return vec3(1.0);
    vec3 dir = gridVector(delta) / spacing;
    uvec3 bits = mix(planes.xxx, planes.yyy, greaterThan(dir, vec3(0)));
    bits = (bits >> uvec3(0, 10, 20)) & 1023u;
    vec3 margin = vec3(bits) * (1.0 / kPlaneScale) - abs(dir);
    return mix(vec3(1.0), margin, notEqual(bits, uvec3(0)));
}

vec3 worldVector(vec3 p) {
    return vec3(grid.basis.x * p.x - grid.basis.y * p.z, p.y, dot(p.xz, grid.basis.yx));
}
vec3 probeAnchor(uint id) {
    vec3 origin = fineProbe(id) ? grid.fine.xyz : grid.origin.xyz;
    return worldVector(origin + probeSpacing(id) * vec3(probeCoord(id)));
}
vec3 probePosition(uint id) { return probeAnchor(id) + probeOffset(id); }

vec2 octSign(vec2 v) { return mix(vec2(-1), vec2(1), greaterThanEqual(v, vec2(0))); }
vec3 octDirection(vec2 uv) {
    vec3 n = vec3(uv, 1.0 - abs(uv.x) - abs(uv.y));
    if (n.z < 0.0) n.xy = (1.0 - abs(n.yx)) * octSign(n.xy);
    return normalize(n);
}
vec2 octEncode(vec3 n) {
    n /= max(1e-7, dot(abs(n), vec3(1)));
    return n.z < 0.0 ? (1.0 - abs(n.yx)) * octSign(n.xy) : n.xy;
}

struct DdgiRay { vec4 radianceDistance; vec4 direction; };
// Each probe owns an 8x8 octahedral map. RG and B/sample count are half pairs.
// Preserve both distance moments as float32 to avoid cancellation near a wall.
struct ProbeTexel {
    uvec2 history;
    vec2 moments;
    uvec2 filtered;
};
vec4 readIrradiance(uvec2 data) {
    return vec4(unpackHalf2x16(data.x), unpackHalf2x16(data.y));
}
uvec2 packIrradiance(vec3 rgb, float weight) {
    return uvec2(packHalf2x16(rgb.rg), packHalf2x16(vec2(rgb.b, weight)));
}
