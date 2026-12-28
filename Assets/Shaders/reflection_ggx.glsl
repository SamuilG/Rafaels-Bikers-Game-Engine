// One temporally progressive sample per trace cell. Give every cell a
// deterministic Cranley-Patterson rotation to avoid repeating screen tiles.
uint reflectionHash(uint v) {
    v ^= v >> 16u;
    v *= 0x7feb352du;
    v ^= v >> 15u;
    v *= 0x846ca68bu;
    return v ^ (v >> 16u);
}

vec2 reflectionSample(ivec2 cell) {
    uint seed = reflectionHash(uint(cell.x) + 65537u * uint(cell.y));
    vec2 rotation = (vec2(seed & 65535u, seed >> 16u) + 0.5) / 65536.0;
    if (stabilizedGgx()) {
        // Scrambled 4x4 strata keep adjacent cells from all sampling the
        // same side of the lobe. Independent rotations break up tile edges.
        uvec2 p = uvec2(cell);
        uvec2 tile = p >> 2u;
        uint h = reflectionHash((tile.x + 65537u * tile.y) ^ 0x68bc21ebu);
        vec2 shift = vec2(h & 65535u, h >> 16u) / 65536.0;
        uvec2 stratum = (p + 2u * p.yx) & 3u;
        rotation = shift + (vec2(stratum) + rotation) * 0.25;
    }
    return fract(rotation + float(pc.mode.w & 4095u) * vec2(0.754877666, 0.569840296));
}

// Isotropic GGX visible normals, following Heitz (JCGT 2018). Stretch the
// view in the tangent plane, sample a projected disk, then unstretch the
// visible hemisphere normal. Work in world axes to avoid tangent seams.
vec3 glossyRay(vec3 v, vec3 n, float alpha, vec2 xi, out float weight) {
    float nv = max(1e-5, dot(n, v));
    vec3 vh = normalize(alpha * (v - n * nv) + n * nv);
    vec3 axis = cross(n, vh);
    if (dot(axis, axis) < 1e-12)
        axis = cross(n, abs(n.z) < 0.99 ? vec3(0,0,1) : vec3(0,1,0));
    axis = normalize(axis);
    float angle = 2.0 * PBR_PI * xi.y;
    vec2 disk = sqrt(xi.x) * vec2(cos(angle), sin(angle));
    float blend = 0.5 * (1.0 + dot(n, vh));
    disk.y = mix(sqrt(max(0.0, 1.0 - disk.x*disk.x)), disk.y, blend);
    vec3 h = axis * disk.x + cross(vh, axis) * disk.y + vh * sqrt(max(0.0, 1.0 - dot(disk, disk)));
    h = normalize(h * alpha + n * ((1.0 - alpha) * max(0.0, dot(n, h))));
    vec3 l = reflect(-v, h);
    float nl = max(0.0, dot(n, l));
    // G2/G1 is the remaining visibility factor after dividing by the VNDF
    // PDF. The filter uses normalized weights. Fresnel and the DFG integral
    // stay in the shared receiver response, exactly once.
    float a2 = alpha * alpha;
    float gv = sqrt(nv * nv * (1.0 - a2) + a2);
    float gl = sqrt(nl * nl * (1.0 - a2) + a2);
    weight = clamp(nl * (nv + gv) / max(1e-7, nl * gv + nv * gl), 0.0, 1.0);
    return l;
}
