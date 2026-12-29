// Signed distance to the ink, in screen pixels. Keep the symbols upright
// even as the ground recedes or the camera looks across a banked surface.
float markerDistance(vec2 p, float up, float scale, out vec3 tint) {
    if (up >= cos(radians(20.0))) {
        tint = vec3(0.035, 0.56, 1.0);
        return abs(length(p) - 2.25 * scale) - 0.55 * scale;
    }
    if (up >= cos(radians(40.0))) {
        tint = vec3(1.0, 0.72, 0.035);
        float edge = max(p.y, 0.8660254 * abs(p.x) - 0.5 * p.y);
        return abs(edge - 1.65 * scale) - 0.62 * scale;
    }
    tint = vec3(1.0, 0.155, 0.045);
    vec2 q = abs(p);
    return max(0.707107 * abs(q.x - q.y) - 0.9 * scale, max(q.x, q.y) - 3.3 * scale);
}
