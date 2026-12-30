layout(set = 0, binding = 8) uniform sampler2D depthMap;
layout(set = 0, binding = 9) uniform sampler2D normals;

#ifdef DDGI_RESTIR_V2
layout(set = 0, binding = 15) uniform sampler2D receiverMaterial;
float receiverRoughness;
#endif

// Both static-emitter paths reconstruct the identical fractional receiver.
bool loadReceiver(ivec2 cell, ivec2 size, ReceiverRows rows, int sx,
                  out vec4 surface, out vec3 normal) {
    float row = clamp(receiverPixelY(rows, float(cell.y)), 0.0, float(size.y - 1));
    ivec2 pixel = ivec2(min(cell.x * sx + sx / 2, size.x - 1), int(row + 0.5));
    float z = texelFetch(depthMap, pixel, 0).r;
    vec4 nr = texelFetch(normals, pixel, 0);
    vec3 n = nr.xyz;
#ifdef DDGI_RESTIR_V2
    receiverRoughness = nr.w;
    if ((grid.revision.y & 1024u) != 0u && (grid.work.y != 0u || stableDi)) {
        // Clearcoat stores AO instead of roughness in the normal texture
        // when deferred sky takeover is enabled. Match the SSR receiver.
        float code = texelFetch(receiverMaterial,pixel,0).r;
        if (code <= -1.0) receiverRoughness = -code - 1.0;
    }
#endif
    if (z < 1.0 && dot(n,n) > 0.25) {
        vec2 uv = (vec2(pixel) + 0.5) / vec2(size);
        // Reconstruct the fractional sample on the same receiver. Snapping
        // back to integer depth here would reintroduce the camera jitter.
        float offset = row - float(pixel.y);
        int adj = clamp(pixel.y + (offset < 0.0 ? -1 : 1), 0, size.y - 1);
        float adjacentDepth = texelFetch(depthMap, ivec2(pixel.x, adj), 0).r;
        float dz = adjacentDepth - z;
        z = receiverDepth(z);
        float invDepth = pc.inverseVP[2].w * z + pc.inverseVP[3].w;
        if (adjacentDepth < 1.0 && abs(pc.inverseVP[2].w * dz) < 0.2 * invDepth) {
            uv.y += offset / float(size.y);
            z += abs(offset) * dz;
        }
        vec4 p = pc.inverseVP * vec4(uv * 2.0 - 1.0, z, 1.0);
        surface = vec4(p.xyz / p.w, p.w);
        normal = normalize(n);
        return true;
    }
    return false;
}

float receiverBias(vec3 point, vec3 n) {
    // A one-ULP clip error is amplified by depth at city coordinates.
    vec3 magnitude = abs(point);
    float ulp = max(magnitude.x, max(magnitude.y, magnitude.z)) * 1.1920929e-7;
    float error = ulp * abs(pc.inverseVP[2].w) * dot(grid.eye.xyz - point, n);
    return clamp(error, kEmitterBias, 0.06);
}
