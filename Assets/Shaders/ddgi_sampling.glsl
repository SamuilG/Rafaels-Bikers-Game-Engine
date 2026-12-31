// Both surface receivers and hit-point feedback use the same visibility test.
layout(std430, set = DDGI_PROBE_SET, binding = 3) readonly buffer ProbeData { ProbeTexel probes[]; };

#ifdef RTGI_HYBRID
// Keep one post-visibility probe for a directional proposal only. The
// irradiance estimate below still interpolates all accepted probes.
uint guideProbe;
float guideProbeWeight;
#endif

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

// Reject light through a confirmed plane. Use the ordinary moment test
// around openings and on surfaces that the survey could not classify.
float planeVisibility(vec3 margin, out float corner) {
    // The footprint of a depth lobe straddles both faces at a concave
    // joint. Its mean is shorter than the ray to the visible edge.
    vec3 pairs = max(margin, margin.yzx);
    corner = 1.0 - smoothstep(0.05, 0.24, min(pairs.x, min(pairs.y, pairs.z)));
    return smoothstep(0.0, kPlaneFade, min(margin.x, min(margin.y, margin.z)));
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
    float available = 0.0;
    bool localSurvey = surveyedLayer(detail);
    for (uint i = 0u; i < 8u; ++i) {
        uvec3 corner = (uvec3(i) >> uvec3(0,1,2)) & 1u;
        uvec3 coord = uvec3(lo) + corner;
        uint id = probeIndex(coord, detail);
        vec3 tri = mix(1.0 - f, f, vec3(corner));
        float weight = tri.x * tri.y * tri.z;
        float state = probeState(id);
        // Classified cells are complete, even if they are inside the wall.
        // The sparse fixed grid may also be dormant far from any geometry.
        if (state > 0.0 || (state < 0.0 && (detail || !largeScene()))) initialized += weight;
        if (state <= 0.0) continue;
        vec3 probe = worldVector((detail ? grid.fine.xyz : grid.origin.xyz) + spacing * vec3(coord)) + probeOffset(id);
        vec3 delta = biased - probe;
        float d = max(length(delta), 1e-5);
        vec3 dir = delta / d;
        if (detail && !localSurvey) ready += weight;
        // Reject probes across the receiver plane before the moment test.
        // Wide variance at windows would otherwise admit exterior sunlight.
        float facing = dot(probe - world, n);
        // A cache hit has a geometric normal. A probe just behind a thin
        // partition must not survive normalization as the sole contributor.
        float side = smoothstep(rtgiCache() ? 0.0 : -0.06, 0.08, facing / normalStep);
        float cosine = max(0.0, -dot(dir, n));
        float w = weight * side * (0.12 + cosine * cosine);
        if (w < 0.00001) continue;
        float joint = 0.0;
        if (localSurvey) {
            // Test the actual cache hit against the surveyed wall. On a
            // sparse city grid the normal bias alone can span several walls.
            vec3 endpoint = rtgiCache() ? world - probe : delta;
            w *= planeVisibility(planeMargins(id, endpoint, spacing), joint);
            if (w < 1e-6) continue;
        }
        available += w;
        vec2 m = moments(id, dir);
        float variance = max(m.y - m.x*m.x, 1e-6);
        float allowance = joint * min(0.12 * d, 1.25 * sqrt(variance));
        float excess = max(d - m.x - allowance, 0.0);
        w *= pow(variance / (variance + excess * excess), grid.settings.z);
        if (w < 0.00001) continue;
        vec4 value = irradiance(id, ivec2(floor(texel)), fract(texel));
        if (value.w <= 0.0) continue;
#ifdef RTGI_HYBRID
        if (w > guideProbeWeight) {
            guideProbeWeight = w;
            guideProbe = id;
        }
#endif
        sum += vec4(sqrt(value.rgb), 1.0) * w;
        if (traceSky()) {
            vec4 s = skyIrradiance(id, ivec2(floor(texel)), fract(texel));
            skySum += vec4(sqrt(s.rgb), s.a) * w;
        }
    }
    // At a joint only a small fraction of the trilinear support can be
    // on this side of both walls. Scale trust to that fraction, with a
    // floor so a vanishing sample cannot light a fully occluded receiver.
    float reference = localSurvey ? clamp(available * 0.15, 0.0005, 0.025) : 0.025;
    // The fixed outdoor layer has no fallback. Keep the old limit
    // for well-supported samples, but scale it down at sparse edges.
    float minWeight = largeScene() && !detail ? clamp(available * 0.02, 0.0005, 0.01) : 0.4 * reference;
    float normalization = max(sum.w, minWeight);
    vec3 average = sum.rgb / normalization;
    sky = skySum / normalization;
    sky.rgb *= sky.rgb;
    coverage = smoothstep(0.0, 1.0, initialized);
    // Fall back to the fixed volume while the local neighborhood fills in.
    float confidence = smoothstep(0.1, 0.9, localSurvey ? initialized : ready) * smoothstep(0.0, reference, sum.w);
    return vec4(average * average, confidence);
}

vec3 gatherIrradiance(vec3 world, vec3 n, vec3 towardEye, bool allowDetail, out vec4 sky, out float coverage,
                      out float trust) {
    sky = vec4(0);
    coverage = 0.0;
    trust = 0.0;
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
        vec3 width = vec3(grid.blendCenter.w, 1.75, grid.blendCenter.w);
        vec3 blend = smoothstep(vec3(0.0), min(width, upper * 0.5), distanceToEdge);
        float weight = blend.x * blend.y * blend.z;
        if (weight > 0.0) {
            local = gatherLevel(world, n, towardEye, q, true, localSky, localCoverage);
            local.a *= weight;
            // The fine grid can follow a receiver above the robust height
            // range of the large fixed grid, including an elevated track.
            if (fade <= 0.0 || (local.a >= 0.9999 && (!traceSky() || localCoverage >= 0.9999))) {
                sky = localSky;
                float gain = largeScene() ? local.a : fade;
                trust = min(gain, local.a);
                coverage = gain * localCoverage;
                return gain * local.rgb;
            }
        }
    }
    if (fade <= 0.0) return vec3(0);
    vec4 coarse = gatherLevel(world, n, towardEye, cells, false, sky, coverage);
    // Unlike sky coverage, this includes post-visibility interpolation support.
    trust = clamp(local.a + (1.0-local.a)*fade*coarse.a, 0.0, 1.0);
    if (largeScene()) {
        if (local.a <= 0.0) {
            coverage *= fade;
            return fade * coarse.rgb;
        }
        float fixedWeight = fade * (1.0 - local.a);
        float fixedSky = coverage * fixedWeight;
        float detailSky = localCoverage * local.a;
        coverage = fixedSky + detailSky;
        sky = (sky * fixedSky + localSky * detailSky) / max(coverage, 1e-6);
        // Blend in the same square-root space as the individual corners.
        vec3 root = sqrt(coarse.rgb) * fixedWeight + sqrt(local.rgb) * local.a;
        return root * root / max(fixedWeight + local.a, 1e-6);
    }
    sky = mix(sky, localSky, local.a);
    // Newly scrolled near cells can borrow a complete coarse sky solution.
    // They must never bring back unoccluded IBL on an indoor receiver.
    coverage = fade * max(coverage, localCoverage * local.a);
    return fade * mix(coarse.rgb, local.rgb, local.a);
}

vec3 gatherIrradiance(vec3 world, vec3 n, vec3 towardEye, bool allowDetail, out vec4 sky, out float coverage) {
    float trust;
    return gatherIrradiance(world,n,towardEye,allowDetail,sky,coverage,trust);
}
