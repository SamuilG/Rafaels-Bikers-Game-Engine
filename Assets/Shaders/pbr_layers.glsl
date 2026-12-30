#include "pbr_specular_ibl.glsl"
#include "pbr_optics.glsl"

// Reconstruct a tangent frame from the actual deformed surface. A singular
// UV chart cannot provide a direction, so fall back to a finite normal basis.
mat3 surfaceFrame(vec3 n) {
    vec3 dx = dFdx(v2fPos), dy = dFdy(v2fPos);
    vec2 du = dFdx(v2fTexCoord), dv = dFdy(v2fTexCoord);
    float det = du.x * dv.y - du.y * dv.x;
    vec3 t = (dx * dv.y - dy * du.y) * sign(det);
    vec3 b = (dy * du.x - dx * dv.x) * sign(det);
    t -= n * dot(n, t);
    if (dot(t,t) < 1e-24 || dot(b,b) < 1e-24) return pbrBasis(n);
    t = normalize(t);
    vec3 y = cross(n,t);
    return mat3(t, dot(b,y) < 0.0 ? -y : y, n);
}

float heightDepth(vec2 uv, vec2 dx, vec2 dy) {
    int source = int(uMaterial.parallax.z);
    if (source == 1) return 1.0 - textureGrad(uTexColor, uv, dx, dy).r;
    if (source == 2) return 1.0 - textureGrad(uTexAO, uv, dx, dy).r;
    if (source == 3) return 1.0 - textureGrad(uTexNormal, uv, dx, dy).a;
    if (source == 4) return 1.0 - textureGrad(uTexColor, uv, dx, dy).a;
    return 1.0 - textureGrad(uHeight, uv, dx, dy).r;
}
vec2 parallaxUv(mat3 frame, vec3 toEye) {
    vec2 uv = v2fTexCoord;
    vec2 dx = dFdx(uv), dy = dFdy(uv);
    vec3 eye = transpose(frame) * toEye;
    float z = abs(eye.z);
    vec2 shift = (eye.xy / max(0.15, z)) * uMaterial.parallax.x;
    if (dot(shift, shift) < 1e-14) return uv;
    int steps = int(ceil(mix(uMaterial.parallax.y, 8.0, clamp(z, 0.0, 1.0))));
    float nearT = 0.0, farT = 0.0;
    if (heightDepth(uv, dx, dy) <= 0.0) return uv;
    for (int i = 1; i <= steps; ++i) {
        farT = float(i) / float(steps);
        if (farT >= heightDepth(uv - shift * farT, dx, dy)) break;
        nearT = farT;
    }
    for (int i = 0; i < 5; ++i) {
        float mid = (nearT + farT) * 0.5;
        if (mid < heightDepth(uv - shift * mid, dx, dy)) nearT = mid;
        else farT = mid;
    }
    return uv - shift * (nearT + farT) * 0.5;
}

// Directional albedo integrated over a uniformly sampled hemisphere using
// a 96 x 96 midpoint rule on (NoL, phi) for Charlie + Ashikhmin visibility.
// Rows: perceptual roughness, columns: NoV, both spaced by 1/8.
float sheenAlbedo(float cosine, float roughness) {
    const float lut[81] = float[](
        2.5699, 0.7719, 0.2750, 0.0896, 0.0246, 0.0052, 0.0007, 0.0000, 0.0000,
        2.5699, 0.7719, 0.2750, 0.0896, 0.0246, 0.0052, 0.0007, 0.0000, 0.0000,
        1.6692, 0.7483, 0.3946, 0.2041, 0.0989, 0.0428, 0.0153, 0.0037, 0.0002,
        1.1717, 0.6635, 0.4334, 0.2845, 0.1819, 0.1103, 0.0609, 0.0280, 0.0077,
        0.9375, 0.5958, 0.4314, 0.3165, 0.2296, 0.1616, 0.1078, 0.0650, 0.0313,
        0.8068, 0.5481, 0.4209, 0.3289, 0.2561, 0.1960, 0.1450, 0.1010, 0.0628,
        0.7263, 0.5146, 0.4102, 0.3336, 0.2716, 0.2189, 0.1727, 0.1313, 0.0935,
        0.6733, 0.4908, 0.4012, 0.3351, 0.2811, 0.2346, 0.1932, 0.1553, 0.1199,
        0.6367, 0.4734, 0.3939, 0.3353, 0.2873, 0.2458, 0.2085, 0.1740, 0.1415
    );
    vec2 grid = clamp(vec2(cosine, roughness), 0.0, 1.0) * 8.0;
    ivec2 p = min(ivec2(grid), ivec2(7));
    vec2 f = grid - vec2(p);
    int i = p.x + p.y * 9;
    return mix(mix(lut[i], lut[i+1], f.x), mix(lut[i+9], lut[i+10], f.x), f.y);
}

float charlie(float noH, float noL, float noV, float roughness) {
    float invAlpha = 1.0 / max(roughness * roughness, 0.025);
    float distribution = (2.0 + invAlpha) * pow(max(0.0, 1.0-noH*noH), invAlpha*0.5) / (2.0*PI);
    return distribution / max(4.0 * (noL + noV - noL * noV), 1e-5);
}

struct SurfaceLayers {
    float coat;
    float coatRoughness;
    vec3 coatNormal;
    vec3 sheen;
    float sheenRoughness;
    float sheenEnergy;
    vec3 tangent;
    vec3 bitangent;
    float anisotropy;
    vec3 diffuseTint;
    float diffuseFraction;
    float transmission;
    float thickness;
    vec3 scattering;
    vec3 film;
};
SurfaceLayers layers;
vec3 layeredDiffuse = vec3(0.0);
vec3 layeredResponse = vec3(0.0);
vec3 layeredReflection = vec3(0.0);

// Branch on per-draw factors, never sampled masks, so implicit gradients
// stay defined and a single layer does not fetch every extension map.
void sampleLayers(vec2 uv, mat3 frame, vec3 N, vec3 V) {
    layers.coat = 0.0;
    layers.coatRoughness = 0.03;
    layers.coatNormal = frame[2];
    if (uMaterial.coat.x > 0.0) {
        layers.coat = uMaterial.coat.x * texture(uCoat, uv).r;
        layers.coatRoughness = max(0.03, uMaterial.coat.y * texture(uCoatRoughness, uv).g);
        if (uMaterial.coat.w > 0.0) {
            vec3 cn = texture(uCoatNormal, uv).xyz * 2.0 - 1.0;
            cn.xy *= uMaterial.coat.z;
            if (dot(cn,cn) > 1e-8) layers.coatNormal = normalize(frame * cn);
        }
    }
    layers.sheen = vec3(0.0);
    layers.sheenRoughness = 0.0;
    layers.sheenEnergy = 0.0;
    if (pbrMax(uMaterial.sheen.rgb) > 0.0) {
        layers.sheen = uMaterial.sheen.rgb * texture(uSheen, uv).rgb;
        layers.sheenRoughness = uMaterial.sheen.a * texture(uSheenRoughness, uv).a;
        layers.sheenEnergy = sheenAlbedo(dot(N,V), layers.sheenRoughness);
    }
    layers.anisotropy = 0.0;
    layers.tangent = frame[0];
    layers.bitangent = frame[1];
    if (uMaterial.fibers.x > 0.0) {
        vec3 aniso = vec3(1.0, 0.5, 1.0);
        if (uMaterial.fibers.z > 0.0) aniso = texture(uAnisotropy, uv).rgb;
        vec2 axis = aniso.rg * 2.0 - 1.0;
        if (dot(axis,axis) < 1e-4) axis = vec2(1.0, 0.0);
        float c = cos(uMaterial.fibers.y), s = sin(uMaterial.fibers.y);
        axis = mat2(c,s,-s,c) * normalize(axis);
        vec3 tangent = frame * vec3(axis,0.0);
        tangent -= dot(tangent,N) * N;
        layers.tangent = dot(tangent,tangent) > 1e-8 ? normalize(tangent) : pbrBasis(N)[0];
        layers.bitangent = cross(N,layers.tangent);
        layers.anisotropy = uMaterial.fibers.x * aniso.b;
    }
    layers.diffuseFraction = 0.0;
    layers.diffuseTint = vec3(1.0);
    if (uMaterial.diffuseTransmission.a > 0.0) {
        layers.diffuseFraction = uMaterial.diffuseTransmission.a * texture(uDiffuseTransmission, uv).a;
        layers.diffuseTint = uMaterial.diffuseTransmission.rgb * texture(uDiffuseTransmissionColor, uv).rgb;
    }
    layers.transmission = 0.0;
    layers.thickness = 0.0;
    if (uMaterial.volume.x > 0.0)
        layers.transmission = uMaterial.volume.x * texture(uTransmission, uv).r;
    if (uMaterial.volume.y > 0.0 && (uMaterial.volume.x > 0.0 || uMaterial.diffuseTransmission.a > 0.0))
        layers.thickness = uMaterial.volume.y * texture(uThickness, uv).g;
    layers.scattering = uMaterial.subsurface.rgb * uMaterial.subsurface.a;
    layers.film = vec3(0.0);
    if (uMaterial.film.x > 0.0) {
        layers.film = vec3(uMaterial.film.x * texture(uIridescence, uv).r, uMaterial.film.y,
            mix(uMaterial.film.z, uMaterial.film.w, texture(uFilmThickness, uv).g));
        layers.film.x *= smoothstep(0.0, 4.0, layers.film.z);
    }
}

float anisotropicGgx(float alpha, vec3 H, vec3 L, vec3 V, float noH, float noL, float noV) {
    float ax = mix(alpha, 1.0, layers.anisotropy * layers.anisotropy);
    vec3 t = layers.tangent, b = layers.bitangent;
    vec3 d = vec3(dot(t,H) / ax, dot(b,H) / alpha, noH);
    float squared = dot(d,d);
    float distribution = 1.0 / max(PI * ax * alpha * squared * squared, 1e-10);
    float smithV = noL * length(vec3(ax*dot(t,V), alpha*dot(b,V), noV));
    float smithL = noV * length(vec3(ax*dot(t,L), alpha*dot(b,L), noL));
    return distribution * 0.5 / max(smithV + smithL, 1e-6);
}

vec3 reflectionEnvironment(vec3 R, float roughness) {
    vec3 radiance = pbrSampleSpecularEnvironment(R, roughness);
    if (layers.anisotropy > 0.0) {
        float width = layers.anisotropy * layers.anisotropy * (1.0 - roughness * roughness);
        vec3 delta = layers.tangent * width * 0.72;
        radiance = 0.4 * radiance + 0.3 * (pbrSampleSpecularEnvironment(normalize(R+delta), roughness)
            + pbrSampleSpecularEnvironment(normalize(R-delta), roughness));
    }
    return radiance;
}

vec3 layerFresnel(vec4 f, float cosine) {
    vec3 base = f.rgb + (f.a - f.rgb) * pbrFifth(1.0 - cosine);
    if (layers.film.x > 0.0)
        base = mix(base, filmReflectance(f.rgb, cosine, layers.film.yz), layers.film.x);
    return base;
}

// Account for energy intercepted by the upper layers before transmitting
// incident light to the base material. The outermost coat has its own normal.
float coatFresnel(float cosine) {
    return layers.coat * (0.04 + 0.96 * pbrFifth(1.0 - cosine));
}
float layerTransmission(float coatF, float sheenE) {
    return (1.0 - coatF) * (1.0 - pbrMax(layers.sheen) * min(1.0, sheenE));
}

// The forward approximation is local. The deferred pass additionally
// redistributes only the diffuse radiance over neighboring skin/wax pixels.
vec3 wrappedDiffuse(float nl, float metal) {
    float radius = uMaterial.absorption.a;
    float wrap = 0.85 * radius / (radius + 0.025);
    float wrapped = max(nl + wrap, 0.0) / ((1.0 + wrap) * (1.0 + wrap));
    return mix(vec3(max(0.0,nl)), vec3(wrapped), layers.scattering * (1.0 - metal));
}

vec3 directLayers(vec3 N, vec3 V, vec3 L, vec3 H, vec3 Li, vec4 f, vec3 compensation,
    vec3 disney, float metal, float alpha, float specGain, bool sampledDiffuse) {
    float nl = dot(N,L), noL = max(nl, 0.0), noV = max(dot(N,V), 0.0001);
    float noH = clamp(dot(N,H), 0.0, 1.0);
    float voH = clamp(dot(V,H), 0.0, 1.0);
    vec3 F = layerFresnel(f, voH);
    float coatF = coatFresnel(voH);
    vec3 reflection = vec3(0.0);
    float sheenE = layers.sheenEnergy;
    if (noL > 0.0) {
        float dv = layers.anisotropy > 0.0 ? anisotropicGgx(alpha, H, L, V, noH, noL, noV)
            : D_GGX(alpha, noH) * V_SmithGGXCorrelated(alpha, noV, noL);
        if (pbrMax(layers.sheen) > 0.0) {
            sheenE = max(sheenE, sheenAlbedo(noL, layers.sheenRoughness));
            reflection = (1.0 - coatF) * layers.sheen *
                charlie(noH, noL, noV, layers.sheenRoughness) / max(1.0, sheenE);
        }
        reflection += layerTransmission(coatF, sheenE) * dv * F * compensation;
        reflection *= noL;
    }
    if (coatF > 0.0) {
        float cnl = clamp(dot(layers.coatNormal, L), 0.0, 1.0);
        float cnv = clamp(dot(layers.coatNormal, V), 0.0001, 1.0);
        float cnh = clamp(dot(layers.coatNormal, H), 0.0, 1.0);
        float a = pbrAlpha(layers.coatRoughness);
        reflection += vec3(coatF * D_GGX(a, cnh) * V_SmithGGXCorrelated(a, cnv, cnl) * cnl);
    }
    // Diffuse transmission uses the reverse hemisphere. Never substitute
    // alpha blending for scattered backlighting.
    vec3 scatter = disney * wrappedDiffuse(nl, metal) * (1.0 - layers.diffuseFraction);
    if (nl < 0.0 && layers.diffuseFraction > 0.0) {
        scatter += (-nl / PI) * layers.diffuseTint * layers.diffuseFraction *
            volumeTransmittance(layers.thickness);
        F = layerFresnel(f, noV);
        coatF = coatFresnel(noV);
    }
    vec3 diffuse = scatter * Li * (1.0 - F) * (1.0 - metal) *
        (1.0 - layers.transmission) * layerTransmission(coatF, sheenE);
    // The unified receiver uses the front-side layeredResponse. Preserve
    // authored backlighting, which cannot be represented by that lobe.
    if (sampledDiffuse && nl > 0.0) diffuse = vec3(0.0);
    layeredDiffuse += diffuse;
#ifdef PBR_LAYER_VISIBILITY
    localLayerResponse = reflection * specGain;
    return diffuse;
#else
    return diffuse + reflection * specGain * Li;
#endif
}

vec3 environmentLayers(vec3 N, vec3 V, vec3 base, float metal, float roughness,
    float ao, vec4 f, vec2 dfg, vec3 compensation) {
    float nv = clamp(dot(N,V), 0.0001, 1.0);
    float cnv = clamp(dot(layers.coatNormal,V), 0.0001, 1.0);
    float coatF = coatFresnel(cnv);
    float baseWeight = layerTransmission(coatF, layers.sheenEnergy);
    vec3 ambientF = f.rgb + (max(vec3(f.a * (1.0-roughness)), f.rgb) - f.rgb) * pbrFifth(1.0-nv);
    vec3 response = pbrSpecularIblResponse(f, dfg, compensation);
    if (layers.film.x > 0.0) {
        vec3 film = filmReflectance(f.rgb, nv, layers.film.yz);
        ambientF = mix(ambientF, film, layers.film.x);
        response = mix(response, film * (dfg.x + dfg.y), layers.film.x);
    }
    float diffuseWeight = baseWeight * (1.0 - metal) * (1.0 - layers.transmission);
    layeredResponse = base * (1.0 - ambientF) * diffuseWeight * (1.0 - layers.diffuseFraction);
    vec3 coatResponse = vec3(0.0);
    if (layers.coat > 0.0) {
        vec2 coatDfg = textureLod(uBrdfLut, vec2(cnv,layers.coatRoughness), 0.0).rg;
        coatResponse = vec3(layers.coat * (0.04 * coatDfg.x + coatDfg.y));
    }
    layeredReflection = ao * (response * baseWeight + coatResponse);
    vec3 result = vec3(0.0);
    if (uScene.iblEnabled == 1) {
        float gain = ao * max(uScene.iblParams.x, 0.0);
        vec3 irradiance = environmentColor(textureLod(uDiffuseEnvironment,
            environmentDirection(N, uScene.iblParams.w), 0.0).rgb, uScene.environmentTint);
        vec3 diffuse = irradiance * layeredResponse;
#ifdef PBR_GBUFFER
        // Defer only front-side diffuse. Back transmission, sheen and coat
        // still require the layer maps and normals available here.
        if (uScene.deferredSky > 0.0) diffuse = vec3(0);
#endif
        if (layers.diffuseFraction > 0.0) {
            vec3 back = environmentColor(textureLod(uDiffuseEnvironment,
                environmentDirection(-N, uScene.iblParams.w), 0.0).rgb, uScene.environmentTint);
            diffuse += back * (1.0 - ambientF) * layers.diffuseTint * diffuseWeight *
                layers.diffuseFraction * volumeTransmittance(layers.thickness);
        }
        diffuse *= gain * max(0.0, uScene.iblParams.y);
        layeredDiffuse += diffuse;
        vec3 R = reflect(-V,N);
        vec3 specular = reflectionEnvironment(R, roughness) * response * baseWeight;
        if (layers.coat > 0.0)
            specular += coatResponse * pbrSampleSpecularEnvironment(reflect(-V,layers.coatNormal), layers.coatRoughness);
        // Approximate the broad fiber environment lobe with the cosine
        // convolution and the integrated sheen response (not the GGX DFG).
        specular += (1.0 - coatF) * layers.sheen * min(1.0, layers.sheenEnergy) * irradiance;
        result = diffuse + specular * gain * max(0.0, uScene.iblParams.z);
    }
    if (layers.transmission > 0.0 && metal < 1.0) {
        vec3 through = glassRadiance(N, V, roughness, layers.thickness);
        result += through * base * (1.0-layerFresnel(f,nv)) * (1.0-metal) * layers.transmission * baseWeight;
    }
    return result;
}
