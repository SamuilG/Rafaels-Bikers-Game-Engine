#include "packed_radiance.glsl"
// Two 32-byte reservoir planes, two 16-byte bounce planes, one counter.
// Keep both colour estimates until the last pass so diagnostic views can
// isolate their contributions without feeding the first-bounce denoiser.
layout(buffer_reference, std430, buffer_reference_align=16) buffer BouncePlanes { uvec4 data[]; };
BouncePlanes bouncePlanes() { return BouncePlanes(floatBitsToUint(ssgi.projection[1].zw)); }
uint bounceOffset(uint count, uint parity) { return (4u + parity) * count; }
uint bounceAge(uvec4 x) { return x.w & 255u; }
uint traceAge(uvec4 x) { return (x.w >> 8u) & 255u; }
uint traceDelay(uvec4 x) { return (x.w >> 16u) & 255u; }
float bounceTrust(uvec4 x) { return unpackHalf2x16(x.z).x; }
