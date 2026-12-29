// GLSL 450 include. Local axes: +Y up, -Z forward.
const vec3 droneBounds = vec3(0.68, 0.24, 0.62);
const vec2 droneRotor = vec2(0.425, 0.36);
const float droneShell = 0.0, droneCarbon = 1.0, droneCyan = 2.0, droneAmber = 3.0;

float droneBox(vec3 p, vec3 halfSize, float radius) {
    vec3 q = abs(p) - halfSize + radius;
    return length(max(q, 0.0)) + min(max(q.x, max(q.y, q.z)), 0.0) - radius;
}

void droneAdd(inout vec2 hit, float d, float material) {
    if (d < hit.x) hit = vec2(d, material);
}

// Distance and material. Folding both axes gives adjacent rotors opposite spin.
vec2 droneMap(vec3 p, vec2 spin) {
    vec2 a = abs(p.xz);
    float u = clamp(dot(a, droneRotor) / dot(droneRotor, droneRotor), 0.0, 1.0);
    vec2 hit = vec2(length(vec3(a - u * droneRotor, p.y)) - 0.044, droneCarbon);

    // Skip a group only when its distance lower bound cannot beat the current hit.
    if (a.x - 0.183 < hit.x) {
        float hull = droneBox(p - vec3(0.0, 0.032, 0.0), vec3(0.183, 0.113, 0.267), 0.082);
        droneAdd(hit, hull, p.y < 0.012 ? droneCarbon : droneShell);
        droneAdd(hit, droneBox(p - vec3(0.0, -0.077, -0.207),
                               vec3(0.114, 0.097, 0.108), 0.054), droneCarbon);
        droneAdd(hit, length(p - vec3(0.0, -0.09, -0.32)) - 0.06, droneCyan);
        droneAdd(hit, length(vec3(a.x - 0.119, p.y - 0.050, p.z - 0.263)) - 0.032, droneAmber);
    }

    vec2 r = a - droneRotor;
    float radial = length(r);
    float y = p.y - 0.064;
    // Guard with a luminous band wrapping over its upper lip.
    float guard = max(abs(radial - 0.202) - 0.022, abs(y) - 0.035);
    droneAdd(hit, guard, y > 0.004 || y < -0.027 ? droneCyan : droneCarbon);
    droneAdd(hit, max(radial - 0.058, abs(p.y - 0.024) - 0.089),
             p.y > 0.087 ? droneShell : droneCarbon);
    if (radial - 0.168 < hit.x) {
        vec2 blade = vec2(dot(r, spin), dot(r, vec2(-spin.y, spin.x)));
        droneAdd(hit, droneBox(vec3(blade, y), vec3(0.165, 0.027, 0.011), 0.009), droneShell);
    }
    return hit;
}

bool traceDrone(vec3 ro, vec3 rd, float time, out float t, out vec3 radiance) {
    // Rebase near the model before clipping so small steps survive distant origins.
    float base = max(0.0, -dot(ro, rd));
    vec3 origin = fma(rd, vec3(base), ro);
    vec3 safeDir = mix(vec3(1e-12), rd, greaterThan(abs(rd), vec3(1e-12)));
    vec3 lo = (-droneBounds - origin) / safeDir;
    vec3 hi = ( droneBounds - origin) / safeDir;
    vec3 nearT = min(lo, hi), farT = max(lo, hi);
    float s = max(-base, max(nearT.x, max(nearT.y, nearT.z)));
    float end = min(farT.x, min(farT.y, farT.z));
    if (s > end) return false;

    float angle = time * 23.0;
    vec2 spin = vec2(cos(angle), sin(angle));
    for (int i = 0; i < 80 && s <= end; ++i) {
        vec3 p = fma(rd, vec3(s), origin);
        vec2 hit = droneMap(p, spin);
        if (abs(hit.x) > 0.0012) {
            s += abs(hit.x);
            continue;
        }

        t = base + s;
        if (hit.y == droneCyan) {
            radiance = vec3(0.045, 0.94, 1.0);
        } else if (hit.y == droneAmber) {
            radiance = vec3(1.0, 0.23, 0.018) * (0.8 + 0.2 * sin(time * 6.0));
        } else {
            // Four tetrahedral samples for a surface normal.
            vec2 k = vec2(1.0, -1.0) * 0.0015;
            vec3 g = k.xyy * droneMap(p + k.xyy, spin).x
                   + k.yyx * droneMap(p + k.yyx, spin).x
                   + k.yxy * droneMap(p + k.yxy, spin).x
                   + k.xxx * droneMap(p + k.xxx, spin).x;
            vec3 n = dot(g, g) > 0.0 ? normalize(g) : -rd;
            vec3 light = normalize(vec3(-0.45, 0.82, -0.55));
            vec3 albedo = hit.y == droneShell ? vec3(0.85, 0.91, 0.98) : vec3(0.032, 0.052, 0.083);
            float rim = pow(1.0 - clamp(dot(n, -rd), 0.0, 1.0), 3.0);
            float shine = pow(max(dot(reflect(rd, n), light), 0.0), 24.0);
            radiance = clamp(albedo * (0.39 + 0.69 * max(dot(n, light), 0.0))
                           + vec3(0.14, 0.31, 0.39) * rim + 0.32 * shine, 0.0, 1.0);
        }
        return true;
    }
    return false;
}
