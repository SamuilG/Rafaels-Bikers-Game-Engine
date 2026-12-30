#ifndef STEER_LOCAL_SHADOW_COMMON
#define STEER_LOCAL_SHADOW_COMMON
// Four symmetric disk taps. Mixed coverage gets another four at complementary
// radii. No frame-varying seed, and the mean squared radius is R^2 / 2.
vec3 localDiskOffset(vec3 axis, float radius, uint sampleId) {
    // Rotate the reference disk from +Y onto the lamp axis continuously
    // across the overhead direction. Only the antipode needs a special case.
    vec3 u = axis.y > -.999999 ? normalize(vec3(1,0,0) -
        (axis.x/(1.0+axis.y)) * (axis + vec3(0,1,0))) : vec3(1,0,0);
    vec3 v = cross(axis,u);
    const vec2 taps[8] = vec2[](
        vec2(.68,.19), vec2(-.68,-.19), vec2(-.19,.68), vec2(.19,-.68),
        vec2(.46,.77), vec2(-.46,-.77), vec2(-.38,.23), vec2(.38,-.23));
    vec2 offset = radius * taps[sampleId];
    return u * offset.x + v * offset.y;
}

// The radius is already faded at the camera limit. Compare the apparent
// radius to tan(cutoff) without evaluating trigonometry per sample. A zero
// policy reproduces the four initial taps and refinement from 12.8.
bool localDiskPair(uint policy, float radius, float distanceToLight) {
    return radius < distanceToLight * (float(policy & 0x7fffu) / 524288.0);
}
bool localDiskRefine(uint policy) {
    return (policy & 0x8000u) == 0u;
}

// Hard shadows retain the original positive tested/blocked masks. For soft
// shadows each negative FP16 channel carries two exact 5-bit codes. Zero
// means no query, 1..17 mean visible fractions 0..1 in steps of 1/16.
float readLocalVisibility(vec2 data, uint bit) {
    if (bit == 0u) return -1.0;
    if (any(lessThan(data, vec2(0.0)))) {
        uint slot = uint(findLSB(bit));
        uint code = (uint(-data[slot >> 1u]) >> (5u * (slot & 1u))) & 31u;
        return code == 0u ? -1.0 : float(code-1u) / 16.0;
    }
    uvec2 masks = uvec2(data);
    if ((masks.x & bit) == 0u) return -1.0;
    return (masks.y & bit) == 0u ? 1.0 : 0.0;
}
#endif
