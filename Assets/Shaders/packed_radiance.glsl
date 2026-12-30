// Nonnegative HDR radiance in one RGB9E5 word.
uint packSignal(vec3 v) {
    float peak = max(max(v.r,v.g),max(v.b,exp2(-16.0)));
    uint e = uint(clamp(floor(log2(peak))+16.0,0.0,31.0));
    uvec3 m = uvec3(min(round(v*exp2(24.0-float(e))),vec3(511.0)));
    return m.x | (m.y<<9u) | (m.z<<18u) | (e<<27u);
}

vec3 unpackSignal(uint v) {
    return vec3(uvec3(v,v>>9u,v>>18u)&511u)*exp2(float(v>>27u)-24.0);
}
