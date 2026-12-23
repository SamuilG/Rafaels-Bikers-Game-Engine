#version 450
#include "tonemap.glsl"

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 0) uniform sampler2D scene;
layout(set = 1, binding = 0) uniform sampler2D sceneDepth;

layout(push_constant) uniform FocusVolume {
    mat4 worldFromClip;
    vec4 centerAndStrength;
    vec4 radiiAndYaw;
    vec4 apexAndBlend;
    vec4 coneVectorAndSrgb;
} pc;

vec3 unproject(vec2 ndc, float depth) {
    vec4 p = pc.worldFromClip * vec4(ndc, depth, 1.0);
    return p.xyz / p.w;
}

// x is the surface's distance to the volume, y the minimum along the
// visible ray. Light the air subtly without shining through a nearer mesh.
vec2 ellipsoid(vec3 eye, vec3 surface) {
    float s = sin(pc.radiiAndYaw.w), c = cos(pc.radiiAndYaw.w);
    mat3 inverseYaw = mat3(c,0,s, 0,1,0, -s,0,c);
    vec3 a = (inverseYaw * (eye - pc.centerAndStrength.xyz)) / pc.radiiAndYaw.xyz;
    vec3 b = (inverseYaw * (surface - pc.centerAndStrength.xyz)) / pc.radiiAndYaw.xyz;
    vec3 ray = b-a;
    float t = clamp(-dot(a,ray) / max(1e-8,dot(ray,ray)), 0.0, 1.0);
    return vec2(length(b),length(a+t*ray)) - 1.0;
}

// Truncate the cone at a small radius so the cork remains readable at
// the apex. Clip the camera ray to the two end planes before minimizing
// radial distance relative to local radius.
vec2 cone(vec3 eye, vec3 surface) {
    float reach = max(0.01,length(pc.coneVectorAndSrgb.xyz));
    vec3 axis = pc.coneVectorAndSrgb.xyz / reach;
    vec3 a = eye - pc.apexAndBlend.xyz;
    vec3 ray = surface - eye;
    float z = dot(a,axis), dz = dot(ray,axis);
    float dzSafe = abs(dz)>1e-6 ? dz : 1e-6;
    vec2 caps = (vec2(0.0,reach)-z)/dzSafe;
    float lo = max(0.0,min(caps.x,caps.y)), hi = min(1.0,max(caps.x,caps.y));
    vec3 p = a - z*axis, v = ray - dz*axis;
    const float slope = 0.155;
    float r = 0.048+slope*z, dr = slope*dz;
    float top = r*dot(p,v) - dr*dot(p,p);
    float bottom = r*dot(v,v) - dr*dot(p,v);
    float nearest = bottom>1e-8 ? clamp(-top/bottom,lo,max(lo,hi)) : (top<0.0 ? hi : lo);
    float d = length(p + nearest*v)/max(0.001,r + nearest*dr) - 1.0;
    float axial = max(-z-dz,z+dz-reach);
    float surfaceDist = max(axial*12.0,length(p+v)/max(0.001,r+dr)-1.0);
    float cork = length(surface-pc.apexAndBlend.xyz)/0.055 - 1.0;
    return vec2(min(cork,surfaceDist),lo<=hi ? d : 1.0);
}

float visibility(vec2 d, float transmission, float feather) {
    float solid = 1.0-smoothstep(0.0,0.10,d.x);
    float air = 1.0-smoothstep(-feather,0.04,d.y);
    return max(solid,transmission*air);
}

void main() {
    ivec2 size = textureSize(sceneDepth,0);
    ivec2 pixel = clamp(ivec2(uv*size),ivec2(0),size-1);
    vec2 ndc = (vec2(pixel)+0.5)*2.0/vec2(size)-1.0;
    float depth = texelFetch(sceneDepth,pixel,0).r;
    vec3 eye = unproject(ndc,0.0);
    vec3 surface = unproject(ndc,min(depth,0.999999));
    float blend = pc.apexAndBlend.w;
    float light = visibility(ellipsoid(eye,surface),0.26,0.75);
    if (blend>0.0)
        light = mix(light,visibility(cone(eye,surface),0.94,0.18),blend);
    vec3 color = texture(scene,uv).rgb;
    bool encoded = pc.coneVectorAndSrgb.w < 0.5;
    vec3 linear = encoded ? srgbToLinear(color) : color;
    linear *= 1.0 - pc.centerAndStrength.w*(1.0-light);
    outColor = vec4(encoded ? linearToSrgb(linear) : linear,1.0);
}
