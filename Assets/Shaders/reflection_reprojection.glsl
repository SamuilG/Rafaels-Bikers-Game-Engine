layout(set=1,binding=10) uniform sampler2D rawHits;
layout(set=1,binding=11) uniform usampler2D rawInfo;
layout(set=1,binding=12) uniform sampler2D previousColor;
layout(set=1,binding=13) uniform usampler2D previousInfo;
layout(set=1,binding=16) uniform texture2D velocity;
layout(location=0) out vec4 filtered;
layout(location=1) out uvec2 info;

float peak(vec3 v) { return max(v.r, max(v.g, v.b)); }

bool inside(ivec2 q) {
    return all(greaterThanEqual(q, ivec2(0))) && all(lessThan(q, textureSize(rawHits, 0)));
}

// A reflection from a plane moves like a virtual point behind the plane.
// Reproject that point, then intersect the previous view ray with the
// receiver plane to predict *both* depths. Rough lobes have no single
// virtual point, so anchor them progressively closer to the receiver.
bool reproject(ivec2 cell, SampleGeometry s, vec3 offset, float gloss,
               out vec4 history, out float age, out float travel, out uint priorKey) {
    priorKey = 0u;
    travel = 0.0;
    if ((pc.mode.z & 2u) == 0u) return false;
    bool mirror = stabilizedGgx() ? gloss == 0.0 : gloss < 0.25;
    uint speed = skinSpeed(s);
    if (speed == 3u) return false;
#ifdef STABILIZED_FILTER
    mat3x4 prevVP = pc.previousBasis;
    float bestHit = 0.0;
#else
    mat3x4 prevVP = mat3x4(pc.transform);
#endif
    vec3 prevForward = vec3(prevVP[0].w, prevVP[1].w, prevVP[2].w);
    if (dot(prevForward, -transpose(mat3(uScene.camera))[2]) < 0.8 ||
        dot(pc.eyeDelta.xyz, pc.eyeDelta.xyz) > 25.0) return false;
    float lengthToHit = hitLength(s.range);
    vec3 virtualPoint = offset + normalize(offset) * (lengthToHit * (1.0 - gloss));
    vec3 fromPrev = virtualPoint - pc.eyeDelta.xyz;
    float projectedDepth = dot(prevForward, fromPrev);
    float denom = dot(fromPrev, s.n);
    if (projectedDepth <= 0.001 || abs(denom) < 1e-6) return false;
    float plane = dot(offset - pc.eyeDelta.xyz, s.n) / denom;
    float z = plane * projectedDepth;
    if (z <= 0.001 || plane > 1.01) return false;
    vec2 prevNdc = (prevVP * fromPrev).xy / projectedDepth;
    if (any(greaterThan(abs(prevNdc), vec2(1.0)))) return false;
    vec2 size = vec2(textureSize(depthMap, 0));
    vec2 pixels = (prevNdc * 0.5 + 0.5) * size - 0.5;
    float receiverMotion = 0.0;
    if ((pc.mode.z & 32u) != 0u) {
        // The motion buffer includes camera motion and jitter. Add only
        // the object's residual to the virtual-point reprojection.
        ivec2 receiver = receiverPixel(cell, int(s.corner));
        vec4 mv = texelFetch(velocity, receiver, 0);
        vec4 prevReceiver = prevVP * (offset - pc.eyeDelta.xyz);
        if (mv.w < 0.5 || mv.z <= 0.0 || prevReceiver.w <= 0.0) return false;
        vec2 projected = (prevReceiver.xy / prevReceiver.w * 0.5 + 0.5) * size - 0.5;
        vec2 residual = vec2(receiver) + mv.xy * size - projected;
        receiverMotion = length(residual);
        if (receiverMotion > 32.0) return false;
        if (receiverMotion > 0.2) pixels += residual;
        z += mv.z - prevReceiver.w;
    }
    travel = length(pixels - vec2(receiverPixel(cell, int(s.corner))));
    vec2 corner = vec2(receiverPixel(ivec2(0), int(s.corner)));
    ivec2 base = ivec2(floor((pixels - corner) / pc.trace.w));
    float expectedHit = (1.0 - plane) * length(fromPrev);
    float sum = 0.0;
    history = vec4(0);
    age = 0.0;
    for (int i = 0; i < 4; ++i) {
        ivec2 q = base + ivec2(i & 1, i >> 1);
        if (!inside(q)) continue;
        SampleGeometry b = unpackGeometry(texelFetch(previousInfo, q, 0).xy);
        if (b.age == 0u || b.z <= 0.0 || abs(b.z - z) > max(0.022, z * 0.025) ||
            abs(b.rough - s.rough) > 0.055 || dot(b.n, s.n) < mix(0.992, 0.945, gloss)) continue;
        // For a rough lobe, a change of hit is expected. Still reject a
        // fast limb that has just vacated a stationary reflector.
        if (skinSpeed(b) >= 2u && (!skinHit(s) || (stabilizedGgx() && s.key != b.key))) continue;
        // Stochastic rays legitimately see different objects each frame.
        // A deterministic mirror must agree on the hit and its distance.
        if (stabilizedGgx() && mirror != (b.rough <= pc.filterParams.x)) continue;
        if (mirror) {
            if ((s.range == 0u) != (b.range == 0u) || s.key != b.key) continue;
            float error = abs(hitLength(b.range) - mix(expectedHit, lengthToHit, gloss));
            if (error > max(0.045, 0.09 * lengthToHit + 0.01 * s.z) + gloss * lengthToHit) continue;
        }
        vec2 delta = abs(pixels - vec2(receiverPixel(q, int(b.corner)))) / pc.trace.w;
        vec2 factors = max(vec2(0.0), 1.0 - delta);
        float w = factors.x * factors.y;
#ifdef STABILIZED_FILTER
        if (!mirror && w > bestHit && b.key != 0u && b.key <= 128u) {
            priorKey = b.key;
            bestHit = w;
        }
#endif
        vec4 old = texelFetch(previousColor, q, 0);
        history += old * w;
        age += min(float(b.age), skinSpeed(b) != 0u ? 2.0 : 48.0) * w;
        sum += w;
    }
    if (sum < 0.2) return false;
    history /= sum;
    age = min(age / sum, pc.filterParams.z - 1.0);
    // A lone surviving corner of the footprint carries little information
    // about an emerging surface. Keep a short history at those boundaries.
    if (stabilizedGgx()) age = mix(min(age, 2.0), age, smoothstep(0.2, 0.85, sum));
    if (speed != 0u) age = min(age, speed == 1u ? 2.0 : 0.5);
    age = mix(age, min(age, 2.0), smoothstep(1.0, 8.0, receiverMotion));
    // Repeated fractional bilinear shifts diffuse fine mirror details even
    // with perfect motion. Limit feedback by the width of that interpolation
    // kernel. Integer shifts and the stochastic GGX lobe keep their history.
    vec2 f = fract((pixels - corner) / pc.trace.w);
    vec2 variance = f * (1.0 - f);
    float blur = 4.0 * max(variance.x, variance.y) * (1.0 - gloss);
    float subpixelCap = 0.75 / max(0.01, blur);
    // Intermediate lobes tolerate a small amount of additional feedback.
    // Maintain the same subpixel limit on sharp mirror detail.
    if (stabilizedGgx()) subpixelCap += 0.75 * gloss;
    age = min(age, subpixelCap);
    return true;
}
