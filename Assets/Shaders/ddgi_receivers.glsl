// Shared by the emitter pass and its four-tap reconstruction. Coordinates
// refer to pixel centers, so the first pixel is at 0, not 0.5.
layout(push_constant) uniform Camera { mat4 inverseVP; uvec4 flags; } pc;

struct ReceiverRows {
    float center;     // screen row
    float pivot;      // corresponding integer row in the receiver buffer
    float radius;     // half-height of the one-sample-per-row band
    float outerRate;  // buffer rows per pixel outside the band
};

ReceiverRows receiverRows(float height, int stepSize) {
    // Find the horizontal ray at the center column of the jittered camera.
    // Anchoring the lattice here keeps it on the road as the camera pitches.
    vec4 p = pc.inverseVP[2] + pc.inverseVP[3];
    float vertical = p.y - grid.eye.y * p.w;
    float dy = pc.inverseVP[1].y - grid.eye.y * pc.inverseVP[1].w;
    if (abs(vertical) >= abs(dy))
        return ReceiverRows(float(stepSize / 2), 0.0, 0.0, 1.0 / float(stepSize));

    // A distant pool of light may only span one or two raster rows. Spend
    // more rows just below the horizon and keep the existing buffer height.
    float center = (0.518 - 0.5 * vertical / dy) * height - 0.5;
    float radius = max(0.0, min(0.025 * height, min(center, height - 1.0 - center)));
    float rate = (height / float(stepSize) - 2.0 * radius) / (height - 2.0 * radius);
    float pivot = round((center + 0.5 - radius) * rate + radius - 0.5);
    return ReceiverRows(center, pivot, radius, rate);
}

float receiverPixelY(ReceiverRows rows, float index) {
    float d = index - rows.pivot;
    float inner = clamp(d, -rows.radius, rows.radius);
    return rows.center + inner + (d - inner) / rows.outerRate;
}

float receiverIndexY(ReceiverRows rows, float pixel) {
    float d = pixel - rows.center;
    return rows.pivot + mix(clamp(d, -rows.radius, rows.radius), d, rows.outerRate);
}

// Foreshortening is strongest along Y. In the dense band, trade horizontal
// samples for vertical coverage. Both passes must agree at the band edges.
int receiverStepX(ReceiverRows rows, int index, int stepSize) {
    return abs(float(index) - rows.pivot) < rows.radius ? 2 * stepSize : stepSize;
}
