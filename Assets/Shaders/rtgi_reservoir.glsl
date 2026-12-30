// Diffuse ReSTIR GI. The camera and its neighbours can reconnect to a
// secondary surface even when that surface lies outside the screen. Each
// 32-byte record describes one selected endpoint, never the resolved image.
struct GiReservoir {
    vec3 point;     // Keep world position at full precision for reconnection.
    uint factors;   // half2(sqrt(G), sum of RIS weights / M)
    uvec4 surface;  // instance, primitive, oct8x2 + bary8x2, RGB8 chroma + age:count
};
layout(buffer_reference, std430, buffer_reference_align=16) buffer GiPlanes { GiReservoir cell[]; };

GiReservoir giEmpty() {
    return GiReservoir(vec3(0), 0u, uvec4(0));
}
GiPlanes giPlanes() { return GiPlanes(floatBitsToUint(ssgi.projection[1].zw)); }
uint giOffset(uint parity) {
    ivec2 gridSize = textureSize(oldGuide, 0);
    return uint(gridSize.x * gridSize.y) * parity;
}
void giStore(GiReservoir r) {
    if (!gl_HelperInvocation)
        giPlanes().cell[giOffset(ssgi.frame & 1u) + pixelId()] = r;
}
GiReservoir giLoad(ivec2 p) {
    uint index = uint(p.x + p.y * textureSize(oldGuide, 0).x);
    return giPlanes().cell[giOffset(1u - (ssgi.frame & 1u)) + index];
}

vec2 giFold(vec2 xy) {
    return (1.0 - abs(xy.yx)) * mix(vec2(-1), vec2(1), greaterThanEqual(xy, vec2(0)));
}
uint giPackNormal(vec3 n) {
    vec2 v = n.xy / dot(abs(n), vec3(1));
    return packSnorm4x8(vec4(n.z >= 0.0 ? v : giFold(v),0,0));
}
vec3 giNormal(uint packed) {
    vec2 v = unpackSnorm4x8(packed).xy;
    vec3 n = vec3(v, 1.0 - abs(v.x) - abs(v.y));
    if (n.z < 0.0) n.xy = giFold(v);
    return normalize(n);
}

// The weight accumulator stores sum(w) until normalized for output.
GiReservoir giWinner;
vec3 giReceiverNormal, giFresh;
float giSum, giGeometry;
uint giM, giAge, giSeed;
uint giSource;
bool giDynamic;
const uint giMaxAge = 4u;
void giStart(vec3 normal, uint seed) {
    giWinner = giEmpty();
    giReceiverNormal = normal;
    giFresh = vec3(0);
    giSum = 0.0;
    giGeometry = 0.0;
    giM = uint(sampleCount()); // Misses and black paths have zero weight but still count.
    giAge = 0u;
    giSource = 0u;
    giSeed = seed ^ 0xf2d4e3b9u;
    giDynamic = false;
}
bool giChoose(float weight, uint stream) {
    giSum += weight;
    float u = float(hashPixel(giSeed + stream * 0x9e3779b9u) >> 8u) / 16777216.0;
    return u * giSum < weight;
}

// The fresh ray is cosine distributed. Its area density is G / pi with
// G = cos(receiver) * cos(hit) / distance². For target Y(L) G / pi the
// initial weight is just Y(L). Sky and MIS-weighted emission stay separate.
void giOffer(vec3 point, vec3 normal, vec3 dir, float distanceToHit,
             uint instance, uint primitive, vec2 bary, vec3 value, uint index) {
    giFresh += value;
    float g = dot(giReceiverNormal, dir) * dot(normal, -dir) / (distanceToHit * distanceToHit);
    if (instance >= uint(ssgi.viewAxes[0].z) || !(g > 0.0)) {
        giDynamic = true;
        return;
    }
    float weight = rtgiLuma(value);
    if (weight > 0.0 && giChoose(weight, index)) {
        // The estimator only uses RGB / Y(RGB). Dividing by the maximum
        // channel retains saturated and very dim hues with the same accuracy.
        vec3 chroma = value / max(value.x, max(value.y,value.z));
        giWinner.point = point;
        giGeometry = g;
        giWinner.surface = uvec4(instance, primitive,
            giPackNormal(normal) | packUnorm4x8(vec4(0,0,bary)), packUnorm4x8(vec4(chroma,0)));
    }
}

// Read only last frame's plane. A stable pixel that skipped its fresh
// rays may carry a matching endpoint forward but cannot reset its age.
void giCarry(ivec2 pixel, vec4 guide) {
    ivec2 p;
    vec4 mv = texelFetch(motionVectors, pixel, 0);
    GiReservoir r = giEmpty();
    if (reprojectGuide(oldGuide, pixel, guide, mv, .95, .01, p)) {
        r = giLoad(p);
        if ((r.surface.w >> 28u) >= giMaxAge) r = giEmpty();
        else r.surface.w += 1u << 28u;
    }
    giStore(r);
}

void giMerge(ivec2 pos, vec3 origin, uint cap, uint stream) {
    GiReservoir r = giLoad(pos);
    uint m = min((r.surface.w >> 24u) & 15u, cap);
    uint age = r.surface.w >> 28u;
    if (m == 0u || age >= giMaxAge) return;
    // A valid group of misses must not disappear from the denominator.
    vec2 factors = unpackHalf2x16(r.factors);
    if (factors.y == 0.0) { giM += m; return; }
    if (!(factors.x > 0.0)) return;
    vec3 delta = r.point - origin;
    float d2 = dot(delta, delta);
    if (d2 < 1e-6 || d2 >= ssgi.radius * ssgi.radius) return;
    vec3 dir = delta * inversesqrt(d2);
    float g = max(0.0, dot(giReceiverNormal, dir)) * max(0.0, dot(giNormal(r.surface.z), -dir)) / d2;
    // Change of solid angle and receiver cosine together, applied once.
    // Reject unstable shifts across grazing silhouettes or close geometry.
    float ratio = g / (factors.x * factors.x);
    if (!(ratio >= .25 && ratio <= 4.0)) return;
    giM += m;
    if (giChoose(factors.y * float(m) * ratio, stream)) {
        giWinner = r;
        giGeometry = g;
        giAge = age + 1u;
        giSource = stream == 0xabc1u ? 1u : 2u;
    }
}

bool giReconnect(vec3 origin) {
    vec3 delta = giWinner.point - origin;
    float d = length(delta);
    float tolerance = max(.001, d * .00004);
    rayQueryEXT ray;
    // Test the actual nearest surface, including cutouts and animated
    // blockers. A clear segment alone does not prove the old endpoint exists.
    rayQueryInitializeEXT(ray, world, cutoutFlags(cutouts()), surfaceMask(),
        origin, .0005, delta / d, d + tolerance);
    traverseMasked(ray, cutouts());
    if (rayQueryGetIntersectionTypeEXT(ray,true) == gl_RayQueryCommittedIntersectionNoneEXT) return false;
    uint id = rayQueryGetIntersectionInstanceCustomIndexEXT(ray,true);
    if (characterHit(id)) return false;
    // A moving triangle may slide within its own plane without changing
    // hit distance. Require the same material point within quantization.
    vec2 bary = rayQueryGetIntersectionBarycentricsEXT(ray,true);
    return id == giWinner.surface.x &&
        rayQueryGetIntersectionPrimitiveIndexEXT(ray,true) == giWinner.surface.y &&
        all(lessThanEqual(abs(bary - unpackUnorm4x8(giWinner.surface.z).zw), vec2(.004))) &&
        abs(rayQueryGetIntersectionTEXT(ray,true) - d) <= tolerance;
}

GiReservoir giTemporalRecord() {
    // sqrt(G) remains representable at both the near plane and 500 m.
    // Only the temporal population (at most 4 + 3) is written back.
    giWinner.factors = packHalf2x16(vec2(sqrt(giGeometry), min(65504.0, giSum / float(giM))));
    giWinner.surface.w = (giWinner.surface.w & 0xffffffu) | (giAge << 28u) | (giM << 24u);
    return giWinner;
}

vec3 giCorrection(vec3 origin, ivec2 pixel, vec4 guide) {
    if (giDynamic || animatedHit || ssgi.viewAxes[1].w <= 0.0 || ssgi.strength <= 0.0) {
        giStore(giEmpty());
        return vec3(0);
    }
    vec4 motion = texelFetch(motionVectors, pixel, 0);
    ivec2 prev;
    if ((ssgi.flags & ssgiHistoryValid) == 0u ||
        !reprojectGuide(oldGuide, pixel, guide, motion, .94, .012, prev)) {
        giStore(giTemporalRecord());
        return vec3(0);
    }
    // Quiet surfaces profit little from resampling. Rotate one full update
    // per 8x8 tile over four frames. Other tiles still publish fresh paths
    // to noisy neighbours. An active filter never consumes unchecked paths.
    if (adaptiveSampling()) {
        vec3 stats = texelFetch(oldMoments, prev, 0).xyz;
        float tolerance = ssgi.viewAxes[1].y * (.03 + stats.x);
        bool quiet = stats.z >= 4.0 && rtgiVariance(stats.xy) < 5.0 * stats.z * tolerance * tolerance;
        uvec2 tile = uvec2(gl_FragCoord.xy) >> 3u;
        uint phase = hashPixel(tile.x + 65536u * tile.y) + ssgi.frame;
        if (quiet && (phase & 3u) != 0u) {
            giStore(giTemporalRecord());
            return vec3(0);
        }
    }
    giMerge(prev, origin, 3u, 0xabc1u);
    // Keep spatial winners out of recursive history. This preserves diversity
    // and avoids copying one neighbour across an entire surface over time.
    GiReservoir temporal = giTemporalRecord();
    const ivec2 taps[4] = ivec2[4](ivec2(1,0),ivec2(1,1),ivec2(0,1),ivec2(-1,1));
    ivec2 offset = taps[hashPixel(giSeed) & 3u];
    ivec2 size = textureSize(oldGuide,0);
    for (int i=0; i<2; ++i) {
        ivec2 p = prev + (i == 0 ? offset : -offset);
        if (any(lessThan(p,ivec2(0))) || any(greaterThanEqual(p,size))) continue;
        vec4 other = texelFetch(oldGuide,p,0);
        if (other.w > 0.0 && dot(guide.xyz,other.xyz) >= .95 &&
            abs(other.w - motion.z) <= max(.03, .012 * motion.z))
            giMerge(p,origin,2u,0xabc2u + uint(i));
    }
    if (giM == uint(sampleCount()) || giSum <= 0.0) {
        giStore(temporal);
        return vec3(0);
    }
    vec3 estimate = vec3(0);
    if (giAge == 0u || giReconnect(origin)) {
        vec3 value = unpackUnorm4x8(giWinner.surface.w).rgb;
        estimate = value * (giSum / (float(giM) * max(rtgiLuma(value), 1e-12)));
    } else {
        // Do not send a known invalid endpoint into the next frame. Keep the
        // zero visibility in this frame's estimator (do not redraw a winner).
        if (giSource == 1u) temporal = giEmpty();
        giSource = 3u;
    }
    giStore(temporal);
    // Retain fresh samples at disocclusions and in high-motion regions.
    // This is a bounded, biased estimator, not full pairwise MIS.
    float mixWeight = mix(.85, .45, smoothstep(4.0,256.0,motionPixelsSquared(motion)));
    return mixWeight * (limited(estimate) - giFresh / float(sampleCount()));
}
