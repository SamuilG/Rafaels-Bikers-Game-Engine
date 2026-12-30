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
    if (!adaptiveSampling() || (ssgi.flags & ssgiHistoryValid) == 0u || ssgi.viewAxes[1].w <= 0.0) return false;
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

// Pixel-shifted R3, distinct from the cosine path's R2. Wrap in integer
// space before conversion so long runs retain all 24 fractional bits.
float emitterSequence(uint id, uint stream, uint stepSize) {
    uint phase = hashPixel(hashPixel(id) ^ stream) + ssgi.frame * stepSize;
    return float(phase >> 8u) * (1.0 / 16777216.0);
}

// Keep the entire conditional mixture for MIS. With just the selected cone,
// a cosine ray that happens to hit a different bright emitter still carries
// its full weight. No candidate or visibility data persists across frames.
const uint maxEmitterCones = 8u; // RtgiSettings::kMaxCandidates
vec4 cones[maxEmitterCones];
float densities[maxEmitterCones];
uint coneCount = 0u;
uint chosenCone = 0u;
float coneWeight = 0.0;

// A proposal is a cone (axis.xyz, 1 - cos(aperture)). The spatial index is
// only a proposal distribution, never a replacement for the actual surface.
// Even hash collisions and truncating a crowded bucket cannot add light.
vec4 chooseEmitter(vec3 origin, vec3 n, uint seed) {
#ifdef RTGI_CACHE
    if (cacheOnly()) return vec4(0);
#endif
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
    uint limit = min(min(count, maxEmitterCones), uint(ssgi.viewAxes[2].x));
    if (limit == 0u) return vec4(0);
    // Systematic subset: cover the whole bucket instead of one contiguous
    // cluster. Keep reservoir decisions separate from the three R3 axes.
    float shift = count > limit ? emitterSequence(id, 0x243f6a88u, 3518319155u) : 0.0;
    float stride = float(count) / float(limit);
    vec4 selected = vec4(0.0);
    for (uint i = 0u; i < limit; ++i) {
        uint at = count > limit ? min(uint((float(i) + shift) * stride), count - 1u) : i;
        uint j = refs.x + at;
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
        if (!(weight > 0.0 && flux.w > 0.0)) continue;
        coneWeight += weight;
        float s2 = clamp(flux.w / d2, 1e-10, 0.85);
        vec4 cone = vec4(axis, s2 / (1.0 + sqrt(1.0 - s2)));
        cones[coneCount] = cone;
        densities[coneCount] = weight / (2.0 * cone.w);
        float pick = float(hashPixel(seed + 0x9e3779b9u * (i + 1u)) >> 8u) * (1.0 / 16777216.0);
        if (pick * coneWeight < weight) {
            selected = cone;
            chosenCone = coneCount;
        }
        ++coneCount;
    }
    return selected;
}

// pi * q(dir) = sum_i P(i) / (2*h_i) over every cone covering dir,
// including overlaps. Squared chord avoids subtracting cosines near one.
float emitterDensity(vec3 dir, bool fromCone) {
    float q = 0.0;
    for (uint i = 0u; i < coneCount; ++i) {
        vec3 chord = dir - cones[i].xyz;
        if ((fromCone && i == chosenCone) || dot(chord, chord) <= 2.0 * cones[i].w)
            q += densities[i];
    }
    return q / coneWeight;
}

float cosineWeight(float cosine, int count, vec3 dir) {
    if (coneCount == 0u) return 1.0;
    float q = emitterDensity(dir, false);
    float p = float(count) * cosine;
    return q > 0.0 ? p / (p + q) : 1.0;
}

vec3 limited(vec3 value) {
    float limit = ssgi.viewAxes[2].w;
    return value * (limit / max(limit, max(value.x, max(value.y, value.z))));
}

vec3 sampleEmission(vec3 origin, vec3 n, vec4 cone, int count) {
    if (cone.w <= 0.0) return vec3(0);
    vec3 axis = abs(cone.z) < 0.99 ? vec3(0,0,1) : vec3(1,0,0);
    vec3 t = normalize(cross(axis, cone.xyz));
    uint pixel = pixelId();
    // Uniform solid angle: h = 1-cos(theta), q = 1/(2*pi*cone.w).
    // Form sin² directly from h to preserve the transverse displacement.
    float h = emitterSequence(pixel, 0x85a308d3u, 2882110345u) * cone.w;
    float angle = 6.28318530718 * emitterSequence(pixel, 0x13198a2eu, 2360945575u);
    vec3 dir = normalize((1.0 - h) * cone.xyz + sqrt(h * (2.0 - h)) *
        (t * cos(angle) + cross(cone.xyz, t) * sin(angle)));
    float cosine = dot(n, dir);
    if (cosine <= 0.0) return vec3(0);
    rayQueryEXT ray;
    emitterRay = true;
    rayQueryInitializeEXT(ray, world, cutoutFlags(cutouts()), surfaceMask(), origin, 0.0005, dir, ssgi.radius);
    traverseMasked(ray, cutouts());
    if (rayQueryGetIntersectionTypeEXT(ray, true) == gl_RayQueryCommittedIntersectionNoneEXT) return vec3(0);
    uint id = rayQueryGetIntersectionInstanceCustomIndexEXT(ray, true);
    if (characterHit(id) && !skinSurfaces()) return vec3(0);
    // Match traceBounce even when a different, DI-owned emitter occludes the target.
    if (ddgiMaterials[id].emission.w < 0.0) return vec3(0);
    if (!any(greaterThan(ddgiMaterials[id].emission.rgb, vec3(0)))) return vec3(0);
    // An occluder can itself emit. Evaluate the actual nearest hit, including
    // alpha-tested and textured emissive meshes, under both distributions.
    Indices indices = Indices(meshes[id].indices);
    uint i = 3u * rayQueryGetIntersectionPrimitiveIndexEXT(ray, true);
    uvec3 tri = uvec3(indices.v[i], indices.v[i+1u], indices.v[i+2u]);
    vec2 uv = rayQueryGetIntersectionBarycentricsEXT(ray, true);
    vec4 base, glow;
    readRayMaterial(id, tri, vec3(1.0 - uv.x - uv.y, uv), base, glow);
    float q = emitterDensity(dir, true);
    return limited(glow.rgb) * (cosine / (float(count) * cosine + q));
}
