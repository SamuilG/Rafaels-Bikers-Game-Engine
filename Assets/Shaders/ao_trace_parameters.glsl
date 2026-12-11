layout(push_constant) uniform AoTraceParameters {
    layout(offset = 0) float halfResolution;
    layout(offset = 4) float strength;
    layout(offset = 8) float radius;
    layout(offset = 12) float useOccluderDepth;
    layout(offset = 16) float bias;
    layout(offset = 20) float ssaoPower;
    layout(offset = 24) float gtaoThickness;
    layout(offset = 28) float gtaoMaxRadiusPixels;
} pc;

float applyAoStrength(float visibility) {
    if (pc.strength == 1.0) return visibility;
    return clamp(1.0 - (1.0 - visibility) * pc.strength, 0.0, 1.0);
}
