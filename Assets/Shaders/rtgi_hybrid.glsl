#include "rtgi_bounce_history.glsl"
#include "rtgi_bounce_proposal.glsl"
#include "environment.glsl"

#ifdef RTGI_CACHE
float guideLuma(uint addressIndex) {
    vec3 value = readIrradiance(probes[addressIndex].filtered).rgb;
    if (traceSky())
        value += readIrradiance(words[skyFiltered(addressIndex)]).rgb *
            (grid.environment.x * grid.environment.y * grid.sky.y);
    return rtgiLuma(value);
}

// Four roughly tetrahedral directions on the 8x8 world-space octahedron.
// Only the selected path reads these lobes. Their contrast steers the
// ray, never its radiance. A uniform field leaves the cosine PDF alone.
vec4 probeLobe(uint id, vec3 n) {
    uint base = id * 64u;
    vec4 e = vec4(guideLuma(base+45u), guideLuma(base+18u),
                  guideLuma(base+49u), guideLuma(base+14u));
    vec3 moment = vec3(e.x-e.y-e.z+e.w, e.x-e.y+e.z-e.w,
                       (e.x+e.y-e.z-e.w)*(2./3.));
    float magnitude = length(moment);
    vec3 axis = moment / max(magnitude, 1e-8);
    float contrast = magnitude / (dot(e,vec4(1.)) + 1e-5);
    return vec4(axis, smoothstep(.05,.7,contrast) * smoothstep(-.6,.2,dot(axis,n)));
}
#endif

struct Continuation {
    vec3 point, normal, diffuse;
    uint seq;
    float weight;
#ifdef RTGI_CACHE
    uint probe;
    float trust;
#endif
};

// The second segment samples light arriving at Q. At R evaluate emission,
// direct lighting and, if enabled, the remaining diffuse feedback.
vec3 traceContinuation(Continuation candidate) {
    vec3 point = candidate.point, n = candidate.normal;
    uint seq = candidate.seq;
    vec4 lobe = vec4(n,0.);
#ifdef RTGI_CACHE
    if (candidate.trust > 0.) {
        lobe = probeLobe(candidate.probe,n);
        lobe.w *= .45 * candidate.trust;
    }
#endif
    uint seed = hashPixel(pixelId() ^ 0xf90365bdu) ^ (seq * 0xad2ce15du);
    uvec3 bits = uvec3(hashPixel(seed),hashPixel(seed^0x93fd3c97u),hashPixel(seed^0xa511e9b3u));
    vec4 sampleDir = bounceProposal(n,lobe.xyz,lobe.w,vec3(bits>>8u)*(1./16777216.));
    vec3 dir = sampleDir.xyz;
    // bounceProposal returns cos(theta) / pdf in solid angle. Apply 1/pi once.
    vec3 diffuse = candidate.diffuse * (sampleDir.w * .318309886);
    vec3 origin = point+n*max(.002, max(max(abs(point.x),abs(point.y)),abs(point.z))*4.76837158e-7);
    rayQueryEXT path;
    rayQueryInitializeEXT(path, world, cutoutFlags(cutouts()), surfaceMask(),origin,.0005,dir,ssgi.radius);
    traverseMasked(path,cutouts());
    if (rayQueryGetIntersectionTypeEXT(path,true)==gl_RayQueryCommittedIntersectionNoneEXT) {
        if (uScene.iblEnabled==0u || ssgi.projection[3].y<=0.) return vec3(0);
        vec3 uv=environmentDirection(dir,uScene.iblParams.w);
        vec3 sky=environmentColor(textureLod(uPrefilteredEnvironment,uv,0.).rgb,uScene.environmentTint);
        // Unified GI already overrides iblParams.y with the sky gain.
        // Use the explicit GI setting once, just as the cache does.
        return diffuse*sky*(uScene.iblParams.x*ssgi.projection[3].y);
    }
    uint id=rayQueryGetIntersectionInstanceCustomIndexEXT(path,true);
    if (characterHit(id) && !skinSurfaces()) return vec3(0);
    Mesh mesh=meshes[id];
    Positions pos=Positions(mesh.positions);
    Indices idx=Indices(mesh.indices);
    uint first=3u*rayQueryGetIntersectionPrimitiveIndexEXT(path,true);
    uvec3 tri=uvec3(idx.v[first],idx.v[first+1u],idx.v[first+2u]);
    vec3 a0=positionAt(pos,tri.x);
    mat4x3 tr=rayQueryGetIntersectionObjectToWorldEXT(path,true);
    vec3 ab=tr*vec4(positionAt(pos,tri.y)-a0,0);
    vec3 ac=tr*vec4(positionAt(pos,tri.z)-a0,0);
    vec3 nor=normalize(cross(ab,ac));
    if(dot(nor,dir)>0.) nor=-nor;
    vec2 b=rayQueryGetIntersectionBarycentricsEXT(path,true);
    vec3 hit=origin+dir*rayQueryGetIntersectionTEXT(path,true);
    vec3 d,e;
    ddgiMaterial(id,tri,vec3(1.-b.x-b.y,b),true,d,e);
    // The camera's emitter proposal does not sample this segment.
    vec3 light = outgoing(hit,nor,d,e,seq^0x6c38b22fu);
#ifdef RTGI_CACHE
    // Match the tail of the probe estimate at Q. This lookup is at R,
    // so it contains neither the direct light above nor a second Q term.
    if (grid.feedback.x>0. && !refreshLocal()) {
        float trust;
        light += grid.feedback.x * cachedBounce(hit,nor,d,trust);
    }
#endif
    return diffuse * light;
}

uint bounceCells() { ivec2 size = textureSize(oldGuide, 0); return uint(size.x*size.y); }
void storeBounce(uvec4 v) {
    if (!gl_HelperInvocation)
        bouncePlanes().data[bounceOffset(bounceCells(),ssgi.frame&1u)+pixelId()] = v;
}

// A permutation of each complete group of 100 assigns exactly 'rate'
// slots. The partial tail gets floor(remaining*rate/100). A pixel may
// consume at most one slot, even at 4 SPP. No first-come atomic quota.
bool bounceSlot(uint id, uint rate, uint cells) {
    uint group = id / 100u;
    uint size = min(100u,cells-group*100u);
    uint phase = hashPixel(group ^ (ssgi.frame*0x85ebca6bu)) % size;
    uint rank = ((id%100u)*(size==100u ? 37u : 1u)+phase)%size;
    return rank < (size*rate)/100u;
}

uvec4 bounceOld;
vec3 bounceCache, bounceRay;
float bounceSupport, bounceMotion;
bool assigned, observed;
Continuation selected;
float weightSum;
uint bounceSamples;
void hybridStart(ivec2 pixel, vec4 guide) {
    bounceCache = bounceRay = vec3(0);
    bounceSupport = bounceMotion = 0.;
    bounceOld = uvec4(0);
    assigned = bounceSlot(pixelId(),uint(ssgi.projection[2].y),bounceCells());
    weightSum = 0.;
    bounceSamples = uint(sampleCount());
#ifdef RTGI_CACHE
    // The primary reservoir still gets every ray. Amortize expensive probe
    // gathers only for temporal hybrid tracing, never for a cache-only view.
    if (ssgi.projection[2].x>0. && ssgi.projection[2].y>0.)
        bounceSamples = min(bounceSamples,2u);
#endif
    observed = assigned;
    if ((ssgi.flags & ssgiHistoryValid)==0u || ssgi.projection[2].x<=0.) return;
    ivec2 prev;
    vec4 motion = texelFetch(motionVectors,pixel,0);
    if (!reprojectGuide(oldGuide,pixel,guide,motion,.95,.01,prev)) return;
    bounceMotion = smoothstep(2.,144.,motionPixelsSquared(motion));
    if (bounceMotion >= 1.) return;
    uint index = uint(prev.y * textureSize(oldGuide,0).x + prev.x);
    bounceOld = bouncePlanes().data[bounceOffset(bounceCells(),1u-(ssgi.frame&1u))+index];
    // Thin updates BEFORE seeing any of this frame's hits. Deciding here
    // keeps misses, dark materials and bright hits on the same schedule.
    if (!assigned || traceAge(bounceOld)<2u || traceDelay(bounceOld)>6u) return;
    vec2 stats = unpackHalf2x16(bounceOld.z);
    float noise = sqrt(max(0.,stats.y)) / (.02+rtgiLuma(unpackSignal(bounceOld.y)));
    float need = max(1.-stats.x, smoothstep(.65,2.5,noise));
    uint random = hashPixel(pixelId() ^ (ssgi.frame*0x548ef113u));
    observed = float(random>>8u) < mix(.12,1.,need)*16777216.;
}

void hybridHit(vec3 point, vec3 n, vec3 diffuse, uint seq) {
    if (ssgi.projection[3].x<=0. || rtgiDebug()!=0u) return;
    vec3 estimate = vec3(0.);
#ifdef RTGI_CACHE
    // A common random phase keeps lanes coherent. At 4 spp this selects
    // {0,2} or {1,3}; at 3 spp it omits one uniform index. Each primary
    // direction has inclusion probability bounceSamples / sampleCount().
    uint count = uint(sampleCount());
    if (bounceSamples<count && (2u*(seq%count) + hashPixel(ssgi.frame)%count)%count >= bounceSamples)
        return;
    guideProbeWeight = 0.;
    guideProbe = 0u;
    float trust;
    estimate = limited(cachedBounce(point,n,diffuse,trust));
    bounceCache += estimate;
    bounceSupport += trust;
#endif
    if (!observed) return;
    float albedo = max(diffuse.r,max(diffuse.g,diffuse.b));
    if (albedo<=0.) return;
    // Streaming selection across P -> Q. Give every diffuse path support,
    // even when an uninitialized or occluded probe predicts no incoming light.
    float hint = rtgiLuma(estimate);
    float weight = sqrt(albedo) * (1. + 2.*hint/(hint+.01));
    weightSum += weight;
    uint random = hashPixel(pixelId()+seq*0x6c8e9cf5u+0xa511e9b3u);
    if (float(random>>8u)*(1./16777216.)*weightSum < weight) {
        selected.point = point;
        selected.normal = n;
        selected.diffuse = diffuse;
        selected.seq = seq;
        selected.weight = weight;
#ifdef RTGI_CACHE
        selected.probe = guideProbe;
        selected.trust = trust;
#endif
    }
}

void hybridFinish(bool fresh) {
    bool traced = fresh && weightSum>0.;
    bool primaryMoving = animatedHit;
    if (traced) {
        if (!gl_HelperInvocation) atomicAdd(bouncePlanes().data[6u*bounceCells()].x,1u);
        // Average over the full subset, including misses and black paths.
        float correction = weightSum / (float(bounceSamples) * selected.weight);
        bounceRay = limited(traceContinuation(selected) * correction);
    }
    if (animatedHit) bounceOld = uvec4(0);
    animatedHit = primaryMoving;
    uint age = bounceAge(bounceOld);
    uint n = traceAge(bounceOld);
    uint delay = traceDelay(bounceOld);
    vec2 stats = unpackHalf2x16(bounceOld.z);
    vec3 cache = unpackSignal(bounceOld.x);
    vec3 ray = unpackSignal(bounceOld.y);
    float history = ssgi.projection[2].x * (1.-.80*bounceMotion);
    if (fresh) {
        float a = min(history, float(age)/float(age+1u));
        cache = mix(bounceCache/float(bounceSamples),cache,a);
        stats.x = mix(bounceSupport/float(bounceSamples),stats.x,a);
        age = min(32u,age+1u);
    }
    if (fresh && observed) {
        float a = min(history,float(n)/float(n+1u));
        float l = rtgiLuma(bounceRay), prev = rtgiLuma(ray);
        // A large early sample otherwise inflates both mean and variance.
        // Use a supported probe prior during warm-up. Repeated hits can
        // push the envelope higher even if the probe missed the source.
        if (n>0u || stats.x>.5) {
            float reference = max(prev,rtgiLuma(cache));
            float sigma = min(sqrt(max(0.,stats.y)), 3.*reference+.006);
            float cap = 8.*reference + 4.*sigma + .12;
            bounceRay *= min(1.,cap/max(.00001,l));
        }
        float delta = rtgiLuma(bounceRay)-prev;
        stats.y = a*(stats.y+(1.-a)*delta*delta);
        ray = mix(bounceRay,ray,a);
        n = min(32u,n+1u);
        delay = 0u;
    } else {
        delay = min(delay+1u,255u);
        // A static receiver can legitimately wait through several rotations
        // of the sparse budget. Moving surfaces still have a short lifetime.
        if (delay>64u || (delay>3u && bounceMotion>.3)) {
            n = 0u;
            ray = vec3(0);
            stats.y = 0.;
        }
    }
    uint flags = (assigned ? 1u : 0u) | (traced ? 2u : 0u);
    storeBounce(uvec4(packSignal(cache),packSignal(ray),packHalf2x16(stats),
        age | (n<<8u) | (delay<<16u) | (flags<<24u)));
}
