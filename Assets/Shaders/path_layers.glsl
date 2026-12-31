// Scene Match only. Keep the shared hit record and reflection shaders
// independent of this additional, TLAS-ordered material table.
struct PathLayerRecord {
    vec4 factors, sheen;
    uint coatMaps, sheenMaps, fiberAndNormal;
    float coatNormalScale;
    uint occlusionMap, specularMap, specularColorMap;
    float occlusionStrength;
};
layout(constant_id=0) const bool pathHasLayers = true;
layout(std430, set=1, binding=7) readonly buffer PathLayerTable { PathLayerRecord pathLayers[]; };

// Material occlusion is distinct from the optional screen-space AO pass.
// It attenuates ambient light at the receiver, never analytic lights.
float pathBaseMaps(uint id, uvec3 tri, vec3 ab, vec3 ac, vec2 bary, float footprint, inout vec4 dielectric) {
#ifdef REFLECTION_TEXTURES
    PathLayerRecord r = pathLayers[id];
    if ((r.occlusionMap | r.specularMap | r.specularColorMap) != 0u &&
        any(notEqual(ddgiMaterials[id].texcoords, uvec2(0)))) {
        DdgiUv stream = DdgiUv(ddgiMaterials[id].texcoords);
        vec2 a = ddgiReadUv(stream, tri.x);
        vec2 du = ddgiReadUv(stream, tri.y) - a, dv = ddgiReadUv(stream, tri.z) - a;
        vec2 uv = a + bary.x * du + bary.y * dv;
        float radius = footprint * sqrt(abs(du.x*dv.y - du.y*dv.x) / max(length(cross(ab, ac)), 1e-10));
        if (any(isnan(uv)) || any(isinf(uv))) return 1.;
        if (r.specularMap != 0u) dielectric.a *= sampleSurface(r.specularMap, uv, radius).a;
        if (r.specularColorMap != 0u) dielectric.rgb *= sampleSurface(r.specularColorMap, uv, radius).rgb;
        if (r.occlusionMap != 0u)
            return mix(1., sampleSurface(r.occlusionMap, uv, radius).r, r.occlusionStrength);
    }
#endif
    return 1.;
}

struct PathLayer {
    float coat, coatAlpha, anisotropy, sheenEnergy;
    vec4 sheen;
    vec3 coatNormal, tangent;
};

PathLayer pathLayerNone() {
    return PathLayer(0., 0., 0., 0., vec4(0.), vec3(0.), vec3(0.));
}

float pathMaxChannel(vec3 c) { return max(c.x, max(c.y, c.z)); }
bool pathLayerActive(PathLayer m) {
    return m.coat > 0. || m.anisotropy > 0. || pathMaxChannel(m.sheen.rgb) > 0.;
}

#include "pbr_sheen.glsl"

// Reconstruct the same UV orientation as surfaceFrame from world edges.
// Ray hits have neither raster derivatives nor implicit texture gradients.
mat3 pathLayerFrame(vec3 n, vec3 ab, vec3 ac, vec2 du, vec2 dv) {
    float orientation = sign(du.x * dv.y - du.y * dv.x);
    vec3 t = (ab * dv.y - ac * du.y) * orientation;
    vec3 b = (ac * du.x - ab * dv.x) * orientation;
    t -= n * dot(n, t);
    if (!(dot(t,t) > 1e-24 && dot(b,b) > 1e-24)) return pbrBasis(n);
    t = normalize(t);
    vec3 y = cross(n,t);
    return mat3(t, dot(b,y) < 0. ? -y : y, n);
}

#ifdef REFLECTION_TEXTURES
// The outer coat and UV axes use the interpolated vertex normal, before
// applying the base normal map. Only reconstruct it for perturbed hits.
vec3 pathFrameNormal(uint id, uvec3 tri, vec2 bary, mat3 normalMatrix, vec3 face) {
    uvec2 normals = ddgiMaterials[id].normals;
    if (all(equal(normals, uvec2(0)))) return face;
    ReflectionMesh mesh = reflectionMeshes[id];
    ReflectionPositions stream = ReflectionPositions(mesh.skinVertices != 0u ? mesh.positions : normals);
    uvec3 i = tri + mesh.skinVertices;
    vec3 a = normalMatrix * reflectionVertex(stream, i.x);
    vec3 b = normalMatrix * reflectionVertex(stream, i.y);
    vec3 c = normalMatrix * reflectionVertex(stream, i.z);
    if (mesh.skinVertices != 0u) {
        a = normalize(a);
        b = normalize(b);
        c = normalize(c);
    }
    vec3 smoothN = (1. - bary.x - bary.y) * a + bary.x * b + bary.y * c;
    if (!(dot(smoothN, smoothN) > 1e-12)) return face;
    smoothN = normalize(smoothN);
    return dot(smoothN, face) < 0. ? -smoothN : smoothN;
}
#endif

PathLayer pathLayerAt(uint id, uvec3 tri, vec3 ab, vec3 ac, vec3 n, vec2 bary,
                      float footprint, vec3 v, mat3 normalMatrix) {
    PathLayerRecord r = pathLayers[id];
    PathLayer m = PathLayer(r.factors.x, 0., r.factors.z, 0., r.sheen, n, vec3(0.));
    if (!pathLayerActive(m)) return pathLayerNone();
    float roughness = r.factors.y;
    vec2 axis = vec2(1., 0.);
    vec3 frameNormal = n;
    bool needsUv = m.anisotropy > 0.;
#ifdef REFLECTION_TEXTURES
    if ((m.coat > 0. || m.anisotropy > 0.) && ddgiMaterials[id].maps.w != 0u &&
        ddgiMaterials[id].normalScale != 0.) {
        vec3 face = normalize(cross(ab, ac));
        if (dot(face, v) < 0.) face = -face;
        frameNormal = pathFrameNormal(id, tri, bary, normalMatrix, face);
        if (dot(frameNormal, v) > .00001) m.coatNormal = frameNormal;
    }
    needsUv = needsUv || (r.coatMaps | r.sheenMaps | r.fiberAndNormal) != 0u;
#endif
    mat3 frame = pbrBasis(frameNormal);
    if (needsUv && any(notEqual(ddgiMaterials[id].texcoords, uvec2(0)))) {
        DdgiUv stream = DdgiUv(ddgiMaterials[id].texcoords);
        vec2 a = ddgiReadUv(stream, tri.x);
        vec2 du = ddgiReadUv(stream, tri.y) - a;
        vec2 dv = ddgiReadUv(stream, tri.z) - a;
        frame = pathLayerFrame(frameNormal, ab, ac, du, dv);
#ifdef REFLECTION_TEXTURES
        vec2 uv = a + bary.x * du + bary.y * dv;
        float radius = footprint * sqrt(abs(du.x*dv.y - du.y*dv.x) / max(length(cross(ab, ac)), 1e-10));
        if (any(isnan(uv)) || any(isinf(uv))) { uv = vec2(0.); radius = 0.; }
        uint coat = r.coatMaps & 0xffffu, coatRough = r.coatMaps >> 16u;
        uint sheen = r.sheenMaps & 0xffffu, sheenRough = r.sheenMaps >> 16u;
        uint fibers = r.fiberAndNormal & 0xffffu, coatNormal = r.fiberAndNormal >> 16u;
        if (coat != 0u) m.coat *= sampleSurface(coat, uv, radius).r;
        if (coatRough != 0u) roughness *= sampleSurface(coatRough, uv, radius).g;
        if (coatNormal != 0u && m.coat > 0.) {
            vec3 cn = sampleSurface(coatNormal, uv, radius).xyz * 2. - 1.;
            cn.xy *= r.coatNormalScale;
            if (dot(cn, cn) > 1e-8) {
                vec3 candidate = normalize(frame * cn);
                if (dot(candidate, v) > .00001) m.coatNormal = candidate;
            }
        }
        if (sheen != 0u) m.sheen.rgb *= sampleSurface(sheen, uv, radius).rgb;
        if (sheenRough != 0u) m.sheen.a *= sampleSurface(sheenRough, uv, radius).a;
        if (fibers != 0u) {
            vec3 sampleAxis = sampleSurface(fibers, uv, radius).rgb;
            vec2 xy = sampleAxis.rg * 2. - 1.;
            if (dot(xy,xy) >= 1e-4) axis = normalize(xy);
            m.anisotropy *= sampleAxis.b;
        }
#endif
    }
    if (m.anisotropy > 0.) {
        float c = cos(r.factors.w), s = sin(r.factors.w);
        vec3 t = frame * vec3(mat2(c, s, -s, c) * axis, 0.);
        t -= dot(t, n) * n;
        m.tangent = dot(t, t) > 1e-8 ? normalize(t) : pbrBasis(n)[0];
    }
    if (pathMaxChannel(m.sheen.rgb) > 0.)
        m.sheenEnergy = sheenAlbedo(dot(n, v), m.sheen.a);
    m.coatAlpha = pbrAlpha(max(.03, roughness));
    return m;
}

// Probabilities for the base mixture, clearcoat and Charlie proposals.
// Uniform hemisphere sampling keeps support at grazing angles where Charlie
// is strongest, including on a purely metallic substrate.
vec3 pathLayerWeights(PathLayer m, vec3 v) {
    float grazing = pow(clamp(1. - dot(m.coatNormal, v), 0., 1.), 5.);
    float coat = m.coat * mix(.2, .7, grazing);
    float sheen = (1. - coat) * pathMaxChannel(m.sheen.rgb) * min(.65, .2 + .5 * m.sheenEnergy);
    return vec3(1. - coat - sheen, coat, sheen);
}

// Same tangent stretch as anisotropicGgx in pbr_layers.glsl. Stretch the
// view, sample a projected disk and unstretch the visible normal (GGX VNDF).
vec3 pathFiberRay(mat3 frame, vec3 v, vec2 a, vec2 xi) {
    vec3 stretch = vec3(a, 1.);
    vec3 vh = normalize((transpose(frame) * v) * stretch);
    vec3 t = dot(vh.xy, vh.xy) > 1e-12 ? normalize(vec3(-vh.y, vh.x, 0.)) : vec3(1.,0.,0.);
    float phi = 2. * PBR_PI * xi.y;
    vec2 p = sqrt(xi.x) * vec2(cos(phi), sin(phi));
    p.y = mix(sqrt(max(0., 1. - p.x*p.x)), p.y, .5 * (1. + vh.z));
    vec3 h = p.x * t + p.y * cross(vh, t) + sqrt(max(0., 1. - dot(p,p))) * vh;
    h.z = max(0., h.z);
    return reflect(-v, frame * normalize(h * stretch));
}

bool pathLayerDirection(PathLayer m, vec3 n, vec3 v, float alpha, float specProbability,
                        vec3 xi, out vec3 l) {
    if (!pathLayerActive(m)) return false;
    vec3 p = pathLayerWeights(m, v);
    float unused;
    if (xi.z < p.y) {
        l = glossyRay(v, m.coatNormal, m.coatAlpha, xi.xy, unused);
    } else if (xi.z >= p.y + p.z && xi.z < p.y + p.z + p.x * specProbability) {
        if (m.anisotropy > 0.) {
            float ax = mix(alpha, 1., m.anisotropy * m.anisotropy);
            l = pathFiberRay(mat3(m.tangent, cross(n, m.tangent), n), v, vec2(ax, alpha), xi.xy);
        } else {
            l = glossyRay(v, n, alpha, xi.xy, unused);
        }
    } else {
        float phi = 2. * PBR_PI * xi.y;
        float z = xi.z < p.y + p.z ? xi.x : sqrt(1. - xi.x);
        l = pbrBasis(n) * vec3(sqrt(max(0., 1. - z*z)) * vec2(cos(phi), sin(phi)), z);
    }
    return true;
}

// Inputs are the base response times NoL and its complete sampling density.
// Return the weighted mixture PDF for both continuation and emitter MIS.
void pathApplyLayers(PathLayer m, vec3 n, vec3 v, vec3 l, float alpha, float specProbability,
                     vec3 compensatedF, inout vec3 diffuse, inout vec3 specular, inout float pdf) {
    if (!pathLayerActive(m)) return;
    vec3 h = normalize(v + l);
    float nl = max(0., dot(n, l)), nv = clamp(dot(n, v), .00001, 1.);
    float nh = clamp(dot(n, h), 0., 1.);
    if (m.anisotropy > 0.) {
        float ax = mix(alpha, 1., m.anisotropy * m.anisotropy);
        mat3 local = transpose(mat3(m.tangent, cross(n, m.tangent), n));
        vec3 stretch = vec3(ax, alpha, 1.);
        vec3 d = (local * h) / stretch;
        float h2 = dot(d, d);
        float distribution = 1. / max(PBR_PI * ax * alpha * h2 * h2, 1e-10);
        float gv = length(stretch * (local * v)), gl = length(stretch * (local * l));
        specular = compensatedF * (nl * distribution * .5 / max(nl * gv + nv * gl, 1e-6));
        pdf = mix(nl / PBR_PI, .5 * distribution / (nv + gv), specProbability);
    }

    // Forward directLayers applies the same reciprocal attenuation to the
    // substrate and places the fabric below the outer dielectric interface.
    float coatF = m.coat * (.04 + .96 * pow(clamp(1. - dot(v, h), 0., 1.), 5.));
    float transmission = 1. - coatF;
    vec3 sheen = vec3(0.);
    if (pathMaxChannel(m.sheen.rgb) > 0.) {
        float energy = max(m.sheenEnergy, sheenAlbedo(nl, m.sheen.a));
        sheen = transmission * m.sheen.rgb * nl * charlie(nh, nl, nv, m.sheen.a) / max(1., energy);
        transmission *= 1. - pathMaxChannel(m.sheen.rgb) * min(1., energy);
    }
    diffuse *= transmission;
    specular = specular * transmission + sheen;
    float coatPdf = 0.;
    float cnl = clamp(dot(m.coatNormal, l), 0., 1.);
    if (m.coat > 0. && cnl > 0.) {
        float cnv = clamp(dot(m.coatNormal, v), .00001, 1.);
        float d = D_GGX(m.coatAlpha, dot(m.coatNormal, h));
        specular += vec3(coatF * d * V_SmithGGXCorrelated(m.coatAlpha, cnv, cnl) * cnl);
        float a2 = m.coatAlpha * m.coatAlpha;
        coatPdf = .5 * d / (cnv + sqrt(a2 + (1. - a2) * cnv * cnv));
    }
    pdf = dot(pathLayerWeights(m, v), vec3(pdf, coatPdf, .5 / PBR_PI));
}
