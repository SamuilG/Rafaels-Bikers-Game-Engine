#pragma once

namespace engine {

// Mirrors Assets/Shaders/ao_trace_parameters.glsl.
struct AoTraceParameters {
    float halfResolution = 0.0f;
    float strength = 0.0f;
    float radius = 0.0f;
    float useOccluderDepth = 0.0f;
    float bias = 0.0f;
    float ssaoPower = 0.0f;
    float gtaoThickness = 0.0f;
    float gtaoMaxRadiusPixels = 0.0f;
};
static_assert(sizeof(AoTraceParameters) == 32);

}
