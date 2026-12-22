// Both surface receivers and hit-point feedback use the same visibility test.
layout(std430, set = DDGI_PROBE_SET, binding = 3) readonly buffer ProbeData { ProbeTexel probes[]; };

// Mirror octahedral seams instead of sampling across unrelated atlas cells.
uint address(uint id, ivec2 xy) {
    if (xy.x < 0 || xy.x > 7) xy = ivec2(clamp(xy.x, 0, 7), 7 - xy.y);
    if (xy.y < 0 || xy.y > 7) xy = ivec2(7 - xy.x, clamp(xy.y, 0, 7));
    return id * 64u + uint(xy.y * 8 + xy.x);
}
vec4 irradiance(uint id, ivec2 texel, vec2 f) {
    vec4 a = readIrradiance(probes[address(id, texel)].filtered);
    vec4 b = readIrradiance(probes[address(id, texel + ivec2(1, 0))].filtered);
    vec4 c = readIrradiance(probes[address(id, texel + ivec2(0, 1))].filtered);
    vec4 d = readIrradiance(probes[address(id, texel + ivec2(1, 1))].filtered);
    return mix(mix(a,b,f.x), mix(c,d,f.x), f.y);
}
vec4 skyIrradiance(uint id, ivec2 texel, vec2 f) {
    vec4 a = readIrradiance(words[skyFiltered(address(id, texel))]);
    vec4 b = readIrradiance(words[skyFiltered(address(id, texel + ivec2(1, 0)))]);
    vec4 c = readIrradiance(words[skyFiltered(address(id, texel + ivec2(0, 1)))]);
    vec4 d = readIrradiance(words[skyFiltered(address(id, texel + ivec2(1, 1)))]);
    return mix(mix(a,b,f.x), mix(c,d,f.x), f.y);
}
vec2 moments(uint id, vec3 direction) {
    vec2 p = octEncode(direction) * 4.0 + 3.5;
    ivec2 q = ivec2(floor(p));
    vec2 f = fract(p);
    vec2 a = probes[address(id, q)].moments;
    vec2 b = probes[address(id, q + ivec2(1, 0))].moments;
    vec2 c = probes[address(id, q + ivec2(0, 1))].moments;
    vec2 d = probes[address(id, q + ivec2(1, 1))].moments;
    return mix(mix(a,b,f.x), mix(c,d,f.x), f.y);
}

vec4 gatherLevel(vec3 world, vec3 n, vec3 towardEye, vec3 cells, bool detail, out vec4 sky, out float coverage) {
    vec3 upper = vec3(grid.counts.xyz) - 1.0;
    vec3 spacing = levelSpacing(detail);
    vec3 localN = gridVector(n) / spacing;
    float normalStep = 1.0 / length(localN);
    // On a city-wide grid a fractional-cell bias can cross a whole building.
    if (largeScene()) normalStep = min(normalStep, grid.basis.w);
    float bias = grid.settings.y * normalStep;
    vec3 biased = world + n * bias;
    vec3 q = cells + localN * bias;
    // A view offset applies only to visible receivers. Feedback passes zero
    // so the cached world-space lighting does not depend on a camera pose.
    if (any(notEqual(towardEye, vec3(0)))) {
        vec3 localView = gridVector(towardEye) / spacing;
        float viewStep = 1.0 / length(localView);
        if (largeScene()) viewStep = min(viewStep, grid.basis.w);
        float viewBias = grid.eye.w * viewStep;
        biased += towardEye * viewBias;
        q += localView * viewBias;
    }
    q = clamp(q, vec3(0), upper);
    ivec3 lo = min(ivec3(q), ivec3(upper) - 1);
    vec3 f = q - vec3(lo);
    vec2 texel = octEncode(n) * 4.0 + 3.5;
    vec4 sum = vec4(0);
    vec4 skySum = vec4(0);
    float initialized = 0.0;
    float ready = 0.0;
    for (uint i = 0u; i < 8u; ++i) {
        uvec3 corner = (uvec3(i) >> uvec3(0,1,2)) & 1u;
        uvec3 coord = uvec3(lo) + corner;
        uint id = probeIndex(coord, detail);
        vec3 tri = mix(1.0 - f, f, vec3(corner));
        float weight = tri.x * tri.y * tri.z;
        float state = probeState(id);
        // Dormant corners far from geometry on a sparse outdoor grid have
        // no sky estimate. Never use the brightness itself as a validity test.
        if (state > 0.0 || (!largeScene() && state < 0.0)) initialized += weight;
        if (state <= 0.0) continue;
        vec3 probe = worldVector((detail ? grid.fine.xyz : grid.origin.xyz) + spacing * vec3(coord)) + probeOffset(id);
        vec3 delta = biased - probe;
        float d = max(length(delta), 1e-5);
        vec3 dir = delta / d;
        if (detail) ready += weight;
        // Reject probes across the receiver plane before the moment test.
        // Wide variance at windows would otherwise admit exterior sunlight.
        float facing = dot(probe - world, n);
        float side = smoothstep(-0.06, 0.08, facing / normalStep);
        float cosine = max(0.0, -dot(dir, n));
        float w = weight * side * (0.12 + cosine * cosine);
        if (w < 0.00001) continue;
        vec2 m = moments(id, dir);
        float variance = max(m.y - m.x*m.x, 1e-6);
        float excess = max(d - m.x, 0.0);
        w *= pow(variance / (variance + excess * excess), grid.settings.z);
        if (w < 0.00001) continue;
        vec4 value = irradiance(id, ivec2(floor(texel)), fract(texel));
        if (value.w <= 0.0) continue;
        sum += vec4(sqrt(value.rgb), 1.0) * w;
        if (traceSky()) {
            vec4 s = skyIrradiance(id, ivec2(floor(texel)), fract(texel));
            skySum += vec4(sqrt(s.rgb), s.a) * w;
        }
    }
    vec3 average = sum.rgb / max(sum.w, 0.01);
    sky = skySum / max(sum.w, 0.01);
    sky.rgb *= sky.rgb;
    coverage = smoothstep(0.0, 1.0, initialized);
    // Fall back to the fixed volume while the local neighborhood fills in.
    float confidence = smoothstep(0.1, 0.9, ready) * smoothstep(0.0, 0.025, sum.w);
    return vec4(average * average, confidence);
}

vec3 gatherIrradiance(vec3 world, vec3 n, vec3 towardEye, bool allowDetail, out vec4 sky, out float coverage) {
    sky = vec4(0);
    coverage = 0.0;
    vec3 p = gridVector(world);
    vec3 cells = (p - grid.origin.xyz) / grid.spacing.xyz;
    vec3 upper = vec3(grid.counts.xyz) - 1.0;
    vec3 edge = min(cells, upper - cells);
    float border = min(edge.x, min(edge.y, edge.z));
    float fade = grid.basis.z > 0.5 ? smoothstep(-1.1, -grid.basis.z, border)
                                    : smoothstep(-grid.basis.z, 0.0, border);
    if (fade <= 0.0 && !(largeScene() && allowDetail)) return vec3(0.0);
    vec4 local = vec4(0.0);
    vec4 localSky = vec4(0);
    float localCoverage = 0.0;
    // The coarse level never reads the camera-following level during feedback.
    // Move the blend envelope continuously while the atlas snaps by whole cells.
    if (allowDetail && grid.fine.w > 0.0) {
        vec3 q = (p - grid.fine.xyz) / levelSpacing(true);
        vec3 relative = q - grid.blendCenter.xyz;
        vec3 distanceToEdge = min(relative, upper - relative);
        vec3 blend = smoothstep(vec3(0.0), min(vec3(1.75), upper * 0.5), distanceToEdge);
        float weight = blend.x * blend.y * blend.z;
        if (weight > 0.0) {
            local = gatherLevel(world, n, towardEye, q, true, localSky, localCoverage);
            local.a *= weight;
            // The fine grid can follow a receiver above the robust height
            // range of the large fixed grid, including an elevated track.
            if (fade <= 0.0 || (local.a >= 0.9999 && (!traceSky() || localCoverage >= 0.9999))) {
                sky = localSky;
                float gain = largeScene() ? local.a : fade;
                coverage = gain * localCoverage;
                return gain * local.rgb;
            }
        }
    }
    if (fade <= 0.0) return vec3(0);
    vec4 coarse = gatherLevel(world, n, towardEye, cells, false, sky, coverage);
    if (largeScene()) {
        float fixedWeight = fade * (1.0 - local.a);
        float fixedSky = coverage * fixedWeight;
        float detailSky = localCoverage * local.a;
        coverage = fixedSky + detailSky;
        sky = (sky * fixedSky + localSky * detailSky) / max(coverage, 1e-6);
        return coarse.rgb * fixedWeight + local.rgb * local.a;
    }
    sky = mix(sky, localSky, local.a);
    // Newly scrolled near cells can borrow a complete coarse sky solution.
    // They must never bring back unoccluded IBL on an indoor receiver.
    coverage = fade * max(coverage, localCoverage * local.a);
    return fade * mix(coarse.rgb, local.rgb, local.a);
}
