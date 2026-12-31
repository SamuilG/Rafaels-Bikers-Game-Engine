// Match the metallic/roughness inputs and correlated Smith visibility of
// forward shading. The integrator carries Fresnel and visibility explicitly.
struct Surface {
    vec3 n, geometric, v;
    vec3 albedo;
    vec4 fresnel;
    float roughness, alpha, specularProbability;
#ifdef PATH_SCENE_MATCH
    vec3 compensation;
    float occlusion;
    PathLayer layer;
#endif
};

struct Scattering {
    vec3 diffuse, specular; // f * (n dot l)
    float pdf;              // complete mixture in solid angle
};

float luminanceOf(vec3 rgb) { return dot(rgb, vec3(.2126, .7152, .0722)); }

vec3 fresnelAt(vec4 f, float cosine) {
    return f.rgb + (f.a - f.rgb) * pow(clamp(1. - cosine, 0., 1.), 5.);
}

Surface makeSurface(vec3 n, vec3 geometric, vec3 v, vec4 base, vec4 dielectric, float roughness) {
    vec3 albedo = base.rgb * (1. - base.a);
    vec4 f = pbrFresnelTerms(base.rgb, base.a, dielectric);
    float spec = luminanceOf(fresnelAt(f, dot(n, v)));
    float diff = luminanceOf(albedo);
    float p = diff <= 0. ? 1. : clamp(spec / (spec + diff), .08, .92);
#ifdef PATH_SCENE_MATCH
    vec2 dfg = textureLod(uBrdfLut, vec2(clamp(dot(n,v), 0., 1.), roughness), 0.).rg;
    return Surface(n, geometric, v, albedo, f, roughness, pbrAlpha(roughness), p,
        pbrEnergyCompensation(f.rgb, dfg), 1., pathLayerNone());
#else
    return Surface(n, geometric, v, albedo, f, roughness, pbrAlpha(roughness), p);
#endif
}

Scattering evaluateBsdf(Surface s, vec3 l) {
    float nl = dot(s.n, l);
    if (nl <= 0. || dot(s.geometric, l) <= 0.)
        return Scattering(vec3(0.), vec3(0.), 0.);
    vec3 h = normalize(l + s.v);
    float nv = clamp(dot(s.n, s.v), .00001, 1.);
    float vh = clamp(dot(s.v, h), 0., 1.);
    vec3 f = fresnelAt(s.fresnel, vh);
    float scatter = 2. * s.roughness * vh * vh - .5;
    vec3 diffuse = s.albedo * (1. - f) * (nl / PBR_PI) *
        (1. + scatter * pow(max(0., 1. - nl), 5.)) * (1. + scatter * pow(1. - nv, 5.));
    float d = D_GGX(s.alpha, dot(s.n, h));
    vec3 specular = f * (nl * d * V_SmithGGXCorrelated(s.alpha, nv, nl));
    // A visible GGX normal reflected about v gives D(h) G1(v) / (4 NoV).
    float a2 = s.alpha * s.alpha;
    float glossyPdf = .5 * d / (nv + sqrt(a2 + (1. - a2) * nv * nv));
#ifdef PATH_SCENE_MATCH
    float pdf = mix(nl / PBR_PI, glossyPdf, s.specularProbability);
    specular *= s.compensation;
    if (pathHasLayers) pathApplyLayers(s.layer, s.n, s.v, l, s.alpha, s.specularProbability, f * s.compensation,
                    diffuse, specular, pdf);
    return Scattering(diffuse, specular, pdf);
#else
    return Scattering(diffuse, specular, mix(nl / PBR_PI, glossyPdf, s.specularProbability));
#endif
}

vec3 scatterDirection(Surface s, vec3 xi) {
#ifdef PATH_SCENE_MATCH
    vec3 layered;
    if (pathHasLayers && pathLayerDirection(s.layer, s.n, s.v, s.alpha, s.specularProbability, xi, layered)) return layered;
#endif
    if (xi.z < s.specularProbability) {
        float unused;
        return glossyRay(s.v, s.n, s.alpha, xi.xy, unused);
    }
    float phi = xi.y * (2. * PBR_PI);
    return pbrBasis(s.n) * vec3(sqrt(xi.x) * vec2(cos(phi), sin(phi)), sqrt(1. - xi.x));
}
