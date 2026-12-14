#pragma once

#include <cmath>
#include <glm/glm.hpp>

// Imported properties follow glTF. Existing scene draws use Legacy() until
// the author explicitly applies imported values or edits an instance.
struct MaterialProperties {
    float normalScale = 1.0f;
    float occlusionStrength = 1.0f;
    float emissiveStrength = 1.0f;
    float specularFactor = 1.0f;
    float ior = 1.5f;
    glm::vec3 specularColorFactor{1.0f};
    bool useSpecularTextures = true;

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
    bool Valid() const {
        return std::isfinite(normalScale) && Unit(occlusionStrength) &&
            std::isfinite(emissiveStrength) && emissiveStrength >= 0.0f &&
            Unit(specularFactor) && std::isfinite(ior) && ior >= 1.0f && Color(specularColorFactor);
    }
    bool operator==(const MaterialProperties&) const = default;
};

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
MaterialInstance MakeMaterialInstance(const Material& source, bool useImported = false) {
    MaterialInstance result;
    if (useImported) result.properties = source.imported;
    result.baseColorFactor = source.baseColorFactor;
    // A missing emissive map used to be sampled as black. Editing e.g. IOR
    // alone must not turn an untextured source into a light.
    if (useImported || source.emissiveTexture >= 0)
        result.emissiveFactor = glm::vec3(source.emissiveFactor);
    result.metallicFactor = source.metallicFactor;
    result.roughnessFactor = source.roughnessFactor;
    return result;
}
