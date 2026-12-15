#pragma once

#include "MaterialInstance.hpp"
#include "ThirdParty/json/json.hpp"
#include <cmath>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace engine {
// Instances store a complete set of factors. Mesh and texture references always
// come from the model and never depend on runtime indices in a saved scene.
inline nlohmann::json SerializeMaterialInstance(const MaterialInstance& instance) {
    if (!instance.Valid()) throw std::runtime_error("Cannot save invalid material instance.");
    const auto& base = instance.baseColorFactor;
    const auto& emission = instance.emissiveFactor;
    const auto& p = instance.properties;
    const auto& specular = p.specularColorFactor;
    nlohmann::json result = {{"baseColorFactor", {base.r, base.g, base.b, base.a}},
        {"emissiveFactor", {emission.r, emission.g, emission.b}},
        {"metallicFactor", instance.metallicFactor}, {"roughnessFactor", instance.roughnessFactor},
        {"properties", {{"normalScale", p.normalScale}, {"occlusionStrength", p.occlusionStrength},
            {"emissiveStrength", p.emissiveStrength}, {"specularFactor", p.specularFactor},
            {"ior", p.ior}, {"specularColorFactor", {specular.r, specular.g, specular.b}},
            {"useSpecularTextures", p.useSpecularTextures}}}};
    auto& properties = result["properties"];
    VisitMaterialExtensions(p, [&](const char* key, const auto& v) {
        if constexpr (std::is_same_v<std::decay_t<decltype(v)>, glm::vec3>)
            properties[key] = {v.r, v.g, v.b};
        else
            properties[key] = v;
    });
    return result;
}

inline MaterialInstance DeserializeMaterialInstance(const nlohmann::json& value) {
    using Json = nlohmann::json;
    const auto number = [](const Json& v) {
        if (!v.is_number()) throw std::runtime_error("Material instance expects numeric factors.");
        const double n = v.get<double>();
        if (!std::isfinite(n) || std::abs(n) > std::numeric_limits<float>::max())
            throw std::runtime_error("Material instance factors must be finite floats.");
        return static_cast<float>(n);
    };
    const auto color = [&](const Json& v, auto& destination) {
        if (!v.is_array() || v.size() != static_cast<std::size_t>(destination.length()))
            throw std::runtime_error("Material instance color has an invalid channel count.");
        for (int i = 0; i < destination.length(); ++i) destination[i] = number(v[i]);
    };
    MaterialInstance result;
    color(value.at("baseColorFactor"), result.baseColorFactor);
    color(value.at("emissiveFactor"), result.emissiveFactor);
    result.metallicFactor = number(value.at("metallicFactor"));
    result.roughnessFactor = number(value.at("roughnessFactor"));
    const auto& p = value.at("properties");
    result.properties.normalScale = number(p.at("normalScale"));
    result.properties.occlusionStrength = number(p.at("occlusionStrength"));
    result.properties.emissiveStrength = number(p.at("emissiveStrength"));
    result.properties.specularFactor = number(p.at("specularFactor"));
    result.properties.ior = number(p.at("ior"));
    color(p.at("specularColorFactor"), result.properties.specularColorFactor);
    result.properties.useSpecularTextures = p.at("useSpecularTextures").get<bool>();
    VisitMaterialExtensions(result.properties, [&](const char* key, auto& field) {
        const auto it = p.find(key);
        if (it == p.end()) return; // Legacy snapshots have no surface extensions.
        using T = std::decay_t<decltype(field)>;
        if constexpr (std::is_same_v<T, glm::vec3>) color(*it, field);
        else if constexpr (std::is_same_v<T, bool>) field = it->get<bool>();
        else if constexpr (std::is_same_v<T, int>) {
            if (!it->is_number_integer() || it->get<double>() < std::numeric_limits<int>::lowest() ||
                it->get<double>() > std::numeric_limits<int>::max())
                throw std::runtime_error("Material instance expects an integer height source or step count.");
            field = it->get<int>();
        } else field = number(*it);
    });
    if (!result.Valid()) throw std::runtime_error("Material instance factors are outside the supported range.");
    return result;
}
} // namespace engine
