// Reads only the previous-frame descriptors. Binding 4 (the current
// radiance attachment during this pass) is deliberately not declared.
layout(set=2, binding=3) uniform sampler2D oldMoments;
layout(set=2, binding=5) uniform sampler2D motionVectors;
layout(set=2, binding=6) uniform sampler2D oldLight;
layout(set=2, binding=7) uniform sampler2D oldGuide;

uint hashPixel(uint seed);
uint pixelId() {
    uint width = rtgiNative() ? uint(ssgiSize().x) : (uint(ssgiSize().x) + 1u) / 2u;
    return uint(gl_FragCoord.y) * width + uint(gl_FragCoord.x);
}

// Rotate the minimum work over four frames. Advance the low-discrepancy
// sequence by one sample on updates, not by four on a 25% schedule. Skipping
// every fourth direction otherwise produces persistent bands on flat floors.
bool reuseSurface(ivec2 pixel, vec4 guide, out uint sampleFrame) {
    sampleFrame = ssgi.frame;
    if (!adaptiveSampling() || (ssgi.flags & ssgiHistoryValid) == 0u) return false;
    vec4 motion = texelFetch(motionVectors, pixel, 0);
    ivec2 prev;
    if (motionPixelsSquared(motion) > ssgiStableSpeedSquared ||
        !reprojectGuide(oldGuide, pixel, guide, motion, 0.92, 0.012, prev)) return false;
    vec4 stats = texelFetch(oldMoments, prev, 0);
    if (stats.z < 8.0 || mod(abs(stats.w), 2.0) > 0.05) return false;
    float sky = texelFetch(oldLight, prev, 0).a;
    if (rtgiError(stats.xyz, sky) >= ssgi.viewAxes[1].y) return false;
    uvec2 p = uvec2(gl_FragCoord.xy);
    uint tile = hashPixel((p.x >> 1u) + 65536u * (p.y >> 1u));
    uint phase = ((p.x & 1u) + 2u * ((p.x ^ p.y) & 1u) + tile) & 3u;
    uint shifted = ssgi.frame + phase;
    uint rate = uint(ssgi.viewAxes[2].z);
    sampleFrame = (shifted >> 2u) * rate + (shifted & 3u);
    return (shifted & 3u) >= rate;
}

bool animatedHit = false;
bool emitterRay = false;
uint surfaceMask() { return (ssgi.flags & (1u << 18u)) != 0u ? 3u : 1u; }
bool skinSurfaces() { return (ssgi.flags & (1u << 19u)) != 0u; }

// World motion alone cannot describe the moving occluder seen by a
// stationary receiver. Only make hits on the changed draws reactive.
bool characterHit(uint id) {
    uint rigid = uint(ssgi.viewAxes[0].z);
    if (id < rigid) return false;
    uint pose = id - rigid;
    uvec2 changed = floatBitsToUint(ssgi.projection[0].zw);
    bool moved = (changed[pose >> 5u] & (1u << (pose & 31u))) != 0u;
    animatedHit = animatedHit || moved || rtgiDebug() == 7u;
    return true;
}

float random01(uint v) { return float(hashPixel(v) >> 8u) * (1.0 / 16777216.0); }

// A proposal is a cone (axis.xyz, 1 - cos(aperture)). The spatial index is
// only a proposal distribution, never a replacement for the actual surface.
// Even hash collisions and truncating a crowded bucket cannot add light.
vec4 chooseEmitter(vec3 origin, vec3 n, uint seed) {
    if ((ssgi.flags & (1u << 20u)) == 0u || rtgiDebug() == 1u || rtgiDebug() == 2u) return vec4(0);
    uint id = pixelId();
    // Permute groups of four consecutive invocations for a strict ceiling.
    uint lane = (id + hashPixel(id >> 2u) + (ssgi.frame ^ (ssgi.frame >> 2u))) & 3u;
    if (lane >= uint(ssgi.viewAxes[2].y)) return vec4(0);
    uvec2 table = ddgiTexels[0];
    if (table.x == 0u) return vec4(0);
    uvec3 cell = uvec3(ivec3(floor(origin * 0.125)));
    uint bucket = (cell.x * 73856093u) ^ (cell.y * 19349663u) ^ (cell.z * 83492791u);
    uvec2 refs = ddgiTexels[table.x + (bucket & table.y)];
    uint count = refs.y - refs.x;
    if (count == 0u) return vec4(0);
    uint limit = min(count, uint(ssgi.viewAxes[2].x));
    uint offset = count > limit ? hashPixel(seed) % count : 0u;
    vec4 selected = vec4(0.0);
    float total = 0.0;
    for (uint i = 0u; i < limit; ++i) {
        uint at = offset + i;
        uint j = refs.x + (at < count ? at : at - count);
        uint a = ddgiTexels[j >> 1u][j & 1u];
        vec4 lamp = uintBitsToFloat(uvec4(ddgiTexels[a], ddgiTexels[a + 1u]));
        vec3 delta = lamp.xyz - origin;
        float d2 = dot(delta, delta);
        if (d2 >= min(lamp.w, ssgi.radius * ssgi.radius) || d2 < 1e-5) continue;
        vec3 axis = delta * inversesqrt(d2);
        float facing = dot(n, axis);
        if (facing <= 0.0) continue;
        vec4 flux = uintBitsToFloat(uvec4(ddgiTexels[a+2u], ddgiTexels[a+3u]));
        float weight = rtgiLuma(flux.rgb) * facing / (d2 + flux.w);
        total += weight;
        if (random01(seed + 0x9e3779b9u * (i + 1u)) * total < weight) {
            float s2 = clamp(flux.w / d2, 1e-6, 0.85);
            selected = vec4(axis, s2 / (1.0 + sqrt(1.0 - s2)));
        }
    }
    return selected;
}

// Balance heuristic conditioned on the selected cone. Each cosine sample
// carries N*p/(N*p+q) inside the cone. The extra sample contributes p/(N*p+q).
// Outside the cone the ordinary estimator retains its full weight.
float cosineWeight(float cosine, int count, vec4 proposal, vec3 dir) {
    if (proposal.w <= 0.0 || dot(dir, proposal.xyz) < 1.0 - proposal.w) return 1.0;
    float ratio = 2.0 * proposal.w * cosine * float(count);
    return ratio / (1.0 + ratio);
}

vec3 limited(vec3 value) {
    float limit = ssgi.viewAxes[2].w;
    return value * (limit / max(limit, max(value.x, max(value.y, value.z))));
}

vec3 sampleEmission(vec3 origin, vec3 n, vec4 cone, int count, uint seed) {
    if (cone.w <= 0.0) return vec3(0);
    vec3 axis = abs(cone.z) < 0.99 ? vec3(0,0,1) : vec3(1,0,0);
    vec3 t = normalize(cross(axis, cone.xyz));
    float c = 1.0 - random01(seed + 17u) * cone.w;
    float angle = 6.28318530718 * random01(seed + 31u);
    vec3 dir = c * cone.xyz + sqrt(max(1.0 - c*c, 0.0)) *
        (t * cos(angle) + cross(cone.xyz, t) * sin(angle));
    float cosine = dot(n, dir);
    if (cosine <= 0.0) return vec3(0);
    rayQueryEXT ray;
    emitterRay = true;
    rayQueryInitializeEXT(ray, world, cutoutFlags(cutouts()), surfaceMask(), origin, 0.0005, dir, ssgi.radius);
    traverseMasked(ray, cutouts());
    if (rayQueryGetIntersectionTypeEXT(ray, true) == gl_RayQueryCommittedIntersectionNoneEXT) return vec3(0);
    uint id = rayQueryGetIntersectionInstanceCustomIndexEXT(ray, true);
    if (characterHit(id) && !skinSurfaces()) return vec3(0);
    if (!any(greaterThan(ddgiMaterials[id].emission.rgb, vec3(0)))) return vec3(0);
    // An occluder can itself emit. Evaluate the actual nearest hit, including
    // alpha-tested and textured emissive meshes, under both distributions.
    Indices indices = Indices(meshes[id].indices);
    uint i = 3u * rayQueryGetIntersectionPrimitiveIndexEXT(ray, true);
    uvec3 tri = uvec3(indices.v[i], indices.v[i+1u], indices.v[i+2u]);
    vec2 uv = rayQueryGetIntersectionBarycentricsEXT(ray, true);
    vec4 base, glow;
    readRayMaterial(id, tri, vec3(1.0 - uv.x - uv.y, uv), base, glow);
    float ratio = 2.0 * cone.w * cosine;
    return limited(glow.rgb) * (ratio / (1.0 + float(count) * ratio));
}
