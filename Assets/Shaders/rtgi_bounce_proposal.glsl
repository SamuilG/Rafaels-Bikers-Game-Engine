vec4 bounceProposal(vec3 n, vec3 axis, float amount, vec3 xi) {
    const float pi = 3.14159265359;
    float p = clamp(amount, 0.0, 0.5);
    vec3 pole = xi.z < p ? axis : n;
    vec3 refAxis = abs(pole.z) < 0.99 ? vec3(0,0,1) : vec3(1,0,0);
    vec3 t = normalize(cross(refAxis, pole));
    float angle = 2.0 * pi * xi.y;
    vec3 dir = normalize(sqrt(1.0 - xi.x) * pole + sqrt(xi.x) *
        (t * cos(angle) + cross(pole, t) * sin(angle)));
    if (p == 0.0) return vec4(dir, pi);
    if (dot(n, dir) < 0.0) dir = normalize(reflect(dir, n));

    // Both preimages contribute to the folded lobe with unit Jacobian.
    float c = max(dot(n, dir), 0.0);
    float folded = max(dot(axis, dir), 0.0) + max(dot(axis, reflect(dir, n)), 0.0);
    float piPdf = (1.0 - p) * c + p * folded;
    return vec4(dir, piPdf > 0.0 ? pi * (c / piPdf) : 0.0);
}
