#pragma once
#include "../Renderer/RenderUtilities/light.hpp"
#include "LocalShadowExclusion.hpp"
#include <array>
#include <vector>
#include <string>
#include <tuple>

namespace engine {
struct SceneLightCandidate {
    uint64_t id;
    std::string name;
    glm::mat4 world;
    LightComponent light;
    bool visible = true;
    LocalShadowExclusion exclusion{};
};
struct SceneLightingData {
    std::vector<GpuLight> lights;
    DirectionalLightState directional;
    std::array<uint64_t, MAX_LIGHTS> lightEntityIds{};
    // Preserve the authored shadow switch even if the static light is at zero power.
    bool primaryShadowEnabled = true;
    // Ray visibility follows the authored switch, including lights without a raster shadow slot.
    uint32_t localShadowMask{};
    LocalShadowExclusion exclusion{};

    uint32_t LightMask(uint64_t entityId) const {
        const auto found = std::find(lightEntityIds.begin(), lightEntityIds.end(), entityId);
        return entityId != 0 && found != lightEntityIds.end()
            ? uint32_t(1) << (found - lightEntityIds.begin()) : 0;
    }
};
inline SceneLightingData BuildSceneLighting(std::vector<SceneLightCandidate> candidates, uint64_t requiredSpotId = 0) {
    candidates.erase(std::remove_if(candidates.begin(), candidates.end(), [](const auto& c) {
        return !c.visible || !c.light.IsValid();
    }), candidates.end());
    // Keep primary selection stable when ECS archetypes/query order change.
    std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    const SceneLightCandidate* primary = nullptr;
    const SceneLightCandidate* requiredSpot = nullptr;
    for (const auto& c : candidates) {
        if (requiredSpotId != 0 && c.id == requiredSpotId && c.light.type == LightType::Spot)
            requiredSpot = &c;
        if (c.light.type != LightType::Directional) continue;
        const auto rank = [](const auto& light) { return std::tuple{!light.light.primaryDirectional, light.name != "MainSun", light.id}; };
        if (!primary || rank(c) < rank(*primary)) primary = &c;
    }
    SceneLightingData result;
    if (primary) {
        result.primaryShadowEnabled = primary->light.castsShadows;
        result.directional = {primary->id, MakeGpuLight(primary->light, primary->world),
            primary->light.shadow, primary->light.castsShadows && primary->light.intensity > 0};
        result.directional.light.params.w = result.directional.castsShadows ? 1.0f : 0.0f;
        result.lights.push_back(result.directional.light);
        result.lightEntityIds.front() = primary->id;
    }
    bool spotAssigned = false;
    for (const auto& c : candidates) {
        if (primary && c.id == primary->id) continue;
        if (result.lights.size() >= MAX_LIGHTS) break;
        // The required spotlight only displaces a light if the list would otherwise fill without it.
        const auto& selected = requiredSpot && result.lights.size() + 1 == MAX_LIGHTS ? *requiredSpot : c;
        if (&selected == requiredSpot) requiredSpot = nullptr;
        auto gpu = MakeGpuLight(selected.light, selected.world);
        if (!spotAssigned && selected.light.type == LightType::Spot && selected.light.castsShadows && selected.light.intensity > 0) {
            gpu.params.w = 2.0f;
            spotAssigned = true;
        }
        if (selected.light.type != LightType::Directional && selected.light.castsShadows)
            result.localShadowMask |= 1u << result.lights.size();
        // A different group must fall back to normal shadows, never skip
        // an unrelated actor. Stable ID ordering also fixes the first owner.
        if (selected.light.type == LightType::Point && selected.light.castsShadows && selected.exclusion.owner &&
            (!result.exclusion.owner || result.exclusion == selected.exclusion)) {
            result.exclusion = selected.exclusion;
            gpu.params.w = kLinkedPointShadow;
        }
        result.lightEntityIds[result.lights.size()] = selected.id;
        result.lights.push_back(gpu);
    }
    return result;
}
} // namespace engine
