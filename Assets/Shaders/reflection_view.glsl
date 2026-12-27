// SSR and ray queries use the same jittered, right-handed perspective
// projection as the depth pass. Solve clip.z / clip.w for view-space Z.
float reflectionViewZ(float depth) {
    vec2 z = uScene.projection[2].zw;
    vec2 w = uScene.projection[3].zw;
    return (w.x - depth * w.y) / (depth * z.y - z.x);
}

vec3 reflectionViewPosition(vec2 uv, float depth) {
    mat4 p = uScene.projection;
    vec2 slope = (uv * 2.0 - 1.0 + p[2].xy) / vec2(p[0][0], p[1][1]);
    return vec3(slope, -1.0) * -reflectionViewZ(depth);
}
