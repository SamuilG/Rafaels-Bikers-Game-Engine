#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_buffer_reference_uvec2 : require
#define SSGI_SET 1
#include "ssgi_common.glsl"
#include "rtgi_bounce_history.glsl"

layout(set=1,binding=7) uniform sampler2D geometryGuide;
layout(set=1,binding=8) uniform sampler2D filteredIndirect;
layout(location=0) out vec4 resolved;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    ivec2 size = textureSize(geometryGuide,0);
    int view = int(ssgi.projection[0].x);
    vec4 first = texelFetch(filteredIndirect,p,0);
    vec4 center = texelFetch(geometryGuide,p,0);
    resolved = first;
    if (view==1) return;
    if (center.w<=0.) {
        if (view!=0) resolved.rgb = vec3(0.);
        return;
    }

    uint base = bounceOffset(uint(size.x*size.y),ssgi.frame&1u);
    if (view>=5) {
        uvec4 raw = bouncePlanes().data[base+uint(p.y*size.x+p.x)];
        uint flags = raw.w>>24u;
        if (view==5) resolved.rgb = (flags&2u)!=0u ? vec3(.08,1.,.24) :
            (flags&1u)!=0u ? vec3(1.,.42,.04) : vec3(.015,.03,.12);
        else if (view==6) resolved.rgb = vec3(bounceTrust(raw));
        else resolved.rgb = vec3(min(1.,float(traceAge(raw))/16.));
        return;
    }

    // Filter sparse paths separately. An unobserved sample has zero
    // weight, whereas a traced black sample retains its full weight.
    vec3 cache = vec3(0.), ray = vec3(0.);
    float wc = 0., wr = 0., support = 0.;
    vec3 peak = vec3(0.);
    float peakY = 0., peakWeight = 0., reliability = 0.;
    for (int y=-1; y<=1; ++y) for (int x=-1; x<=1; ++x) {
        ivec2 q = p + ivec2(x,y);
        if (any(lessThan(q,ivec2(0))) || any(greaterThanEqual(q,size))) continue;
        float w = guideWeight(center,texelFetch(geometryGuide,q,0));
        if (w<=0.) continue;
        uvec4 raw = bouncePlanes().data[base+uint(q.y*size.x+q.x)];
        if (bounceAge(raw)>0u) {
            float weight = w * (x==0 && y==0 ? 4. : 1.);
            cache += weight*unpackSignal(raw.x);
            support += weight*bounceTrust(raw);
            wc += weight;
        }
        if (traceAge(raw)>0u && ssgi.projection[2].y>0.) {
            vec3 value = unpackSignal(raw.y);
            float samples = float(traceAge(raw));
            float freshness = 1. / (1.+.04*float(traceDelay(raw)));
            float weight = w * min(1.,samples*.25) * freshness;
            float luma = rtgiLuma(value);
            float variance = unpackHalf2x16(raw.z).y;
            float signal = (luma+.002)*(luma+.002)*min(12.,samples);
            reliability += weight * freshness * min(1.,samples*.125) * signal/(signal+variance);
            vec3 contribution = weight * value;
            if (weight*luma > peakY) {
                peakY = weight*luma;
                peak = contribution;
                peakWeight = weight;
            }
            ray += contribution;
            wr += weight;
        }
    }
    // Winsorize just the brightest tap against its same-surface peers.
    // Scale RGB together, and leave edges with insufficient support alone.
    float other = wr-peakWeight;
    if (other > 1.5*peakWeight && peakY>0.) {
        float limit = 4.*rtgiLuma(ray-peak)/other + .002;
        ray -= peak * max(0.,1.-limit*peakWeight/peakY);
    }
    // Both terms estimate the same transport. Interpolate their normalized
    // values. Only a supported cache can take over from noisy explicit rays.
    float trust = clamp(support/max(.00001,wc),0.,1.);
    float quality = clamp(reliability/max(.00001,wr),0.,1.);
    float share = wr>0. ? mix(1.,.3*quality,trust) : 0.;
    float gain = ssgi.projection[3].x;
    cache *= gain*(1.-share)/max(.00001,wc);
    ray *= gain*share/max(.00001,wr);
    resolved.rgb = view==3 ? cache : view==4 ? ray : cache+ray;
    if (view==0) resolved.rgb += first.rgb;
}
