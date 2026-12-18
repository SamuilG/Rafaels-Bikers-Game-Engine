#pragma once

#include <cmath>
#include <glm/glm.hpp>

// Shared glTF materials and their first editor override use the same factors.
// Runtime-created meshes can still use the legacy shading defaults.
struct MaterialProperties {
    float normalScale = 1.0f;
    float occlusionStrength = 1.0f;
    float emissiveStrength = 1.0f;
    float specularFactor = 1.0f;
    float ior = 1.5f;
    glm::vec3 specularColorFactor{1.0f};
    bool useSpecularTextures = true;

    // Surface layers. Zero coverage and black sheen keep old scenes unchanged.
    float clearcoatFactor = 0.0f;
    float clearcoatRoughness = 0.0f;
    float clearcoatNormalScale = 1.0f;
    glm::vec3 sheenColor{0.0f};
    float sheenRoughness = 0.0f;

    float anisotropyStrength = 0.0f;
    float anisotropyRotation = 0.0f; // tangent-space angle in radians
    float diffuseTransmissionFactor = 0.0f;
    glm::vec3 diffuseTransmissionColor{1.0f};
    float parallaxScale = 0.0f;
    int parallaxSteps = 24;
    int heightSource = 0; // height R, base R, AO R, normal A, base A

    float transmissionFactor = 0.0f;
    float thickness = 0.0f; // 0 = thin sheet
    glm::vec3 attenuationColor{1.0f};
    float attenuationDistance = 0.0f; // 0 represents infinite distance
    float subsurfaceFactor = 0.0f;
    glm::vec3 subsurfaceColor{1.0f, 0.35f, 0.2f};
    float subsurfaceRadius = 0.03f; // world units
    float iridescenceFactor = 0.0f;
    float iridescenceIor = 1.3f;
    float iridescenceThicknessMin = 100.0f; // nanometers
    float iridescenceThicknessMax = 400.0f;
    bool useExtensionTextures = true;
    float fadeOutDistance = 0.0f; // Camera distance in world units, zero keeps the material visible.

    // POM only changes UVs. It can use the ordinary deferred lighting path.
    bool UsesLayers() const {
        return clearcoatFactor > 0 || sheenColor != glm::vec3(0) ||
            anisotropyStrength > 0 || diffuseTransmissionFactor > 0 ||
            iridescenceFactor > 0 || subsurfaceFactor > 0 || transmissionFactor > 0;
    }

    static MaterialProperties Legacy() {
        MaterialProperties p;
        p.normalScale = 2.5f;
        p.emissiveStrength = 5.0f;
        p.useSpecularTextures = false;
        return p;
    }

    static bool Unit(float x) { return x >= 0.0f && x <= 1.0f; }
    static bool Color(glm::vec3 c) {
        return glm::all(glm::greaterThanEqual(c, glm::vec3(0))) &&
            std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z);
    }
    static bool UnitColor(glm::vec3 c) { return Unit(c.r) && Unit(c.g) && Unit(c.b); }
    static bool Nonnegative(float x) { return std::isfinite(x) && x >= 0.0f; }
    bool Valid() const {
        return std::isfinite(normalScale) && Unit(occlusionStrength) &&
            Nonnegative(emissiveStrength) && Nonnegative(fadeOutDistance) && Unit(specularFactor) &&
            std::isfinite(ior) && ior >= 1.0f && Color(specularColorFactor) &&
            Unit(clearcoatFactor) && Unit(clearcoatRoughness) && std::isfinite(clearcoatNormalScale) &&
            UnitColor(sheenColor) && Unit(sheenRoughness) &&
            Unit(anisotropyStrength) && std::isfinite(anisotropyRotation) &&
            Unit(diffuseTransmissionFactor) && UnitColor(diffuseTransmissionColor) &&
            Nonnegative(parallaxScale) && parallaxScale <= 0.2f &&
            parallaxSteps >= 8 && parallaxSteps <= 64 && heightSource >= 0 && heightSource <= 4 &&
            Unit(transmissionFactor) && Nonnegative(thickness) &&
            UnitColor(attenuationColor) && Nonnegative(attenuationDistance) &&
            Unit(subsurfaceFactor) && UnitColor(subsurfaceColor) &&
            std::isfinite(subsurfaceRadius) && subsurfaceRadius > 0.0f &&
            Unit(iridescenceFactor) && std::isfinite(iridescenceIor) && iridescenceIor >= 1.0f &&
            Nonnegative(iridescenceThicknessMin) && std::isfinite(iridescenceThicknessMax) &&
            iridescenceThicknessMax >= iridescenceThicknessMin;
    }
    bool operator==(const MaterialProperties&) const = default;
};

// Saved scene parameters and material.extras.steer use identical names.
// Keep the original material fields mandatory in the phase-one scene format.
template<class Properties, class Visitor>
void VisitMaterialExtensions(Properties& p, Visitor visit) {
    visit("fadeOutDistance", p.fadeOutDistance);
    visit("clearcoatFactor", p.clearcoatFactor);
    visit("clearcoatRoughness", p.clearcoatRoughness);
    visit("clearcoatNormalScale", p.clearcoatNormalScale);
    visit("sheenColor", p.sheenColor);
    visit("sheenRoughness", p.sheenRoughness);
    visit("anisotropyStrength", p.anisotropyStrength);
    visit("anisotropyRotation", p.anisotropyRotation);
    visit("diffuseTransmissionFactor", p.diffuseTransmissionFactor);
    visit("diffuseTransmissionColor", p.diffuseTransmissionColor);
    visit("parallaxScale", p.parallaxScale);
    visit("parallaxSteps", p.parallaxSteps);
    visit("heightSource", p.heightSource);
    visit("transmissionFactor", p.transmissionFactor);
    visit("thickness", p.thickness);
    visit("attenuationColor", p.attenuationColor);
    visit("attenuationDistance", p.attenuationDistance);
    visit("subsurfaceFactor", p.subsurfaceFactor);
    visit("subsurfaceColor", p.subsurfaceColor);
    visit("subsurfaceRadius", p.subsurfaceRadius);
    visit("iridescenceFactor", p.iridescenceFactor);
    visit("iridescenceIor", p.iridescenceIor);
    visit("iridescenceThicknessMin", p.iridescenceThicknessMin);
    visit("iridescenceThicknessMax", p.iridescenceThicknessMax);
    visit("useExtensionTextures", p.useExtensionTextures);
}

// Value snapshots can safely outlive the ECS query (including portal draws).
// Textures, alpha mode and cutoff always come from the referenced mesh material.
struct MaterialInstance {
    MaterialProperties properties = MaterialProperties::Legacy();
    glm::vec4 baseColorFactor{1.0f};
    glm::vec3 emissiveFactor{0.0f};
    float metallicFactor = 1.0f;
    float roughnessFactor = 1.0f;

    bool Valid() const {
        return properties.Valid() && MaterialProperties::Color(emissiveFactor) &&
            glm::all(glm::greaterThanEqual(baseColorFactor, glm::vec4(0))) &&
            glm::all(glm::lessThanEqual(baseColorFactor, glm::vec4(1))) &&
            MaterialProperties::Unit(metallicFactor) && MaterialProperties::Unit(roughnessFactor);
    }
    bool operator==(const MaterialInstance&) const = default;
};

template<class Material>
MaterialInstance MakeMaterialInstance(const Material& source, bool useImported) {
    MaterialInstance result;
    if (useImported) result.properties = source.imported;
    result.baseColorFactor = source.baseColorFactor;
    // glTF permits emission from just a factor, with no texture.
    if (useImported || source.emissiveTexture >= 0)
        result.emissiveFactor = glm::vec3(source.emissiveFactor);
    result.metallicFactor = source.metallicFactor;
    result.roughnessFactor = source.roughnessFactor;
    return result;
}

template<class Material>
MaterialInstance MakeMaterialInstance(const Material& source) {
    return MakeMaterialInstance(source, source.fromGltf);
}
