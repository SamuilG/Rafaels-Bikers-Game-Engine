#pragma once

#include "NumericFields.hpp"
#include "../Scene/model_loader/engine_model.hpp"
#include "SwitchLanguage.hpp"
#include <imgui.h>
#include <algorithm>
#include <cfloat>
#include <optional>

namespace engine {
inline bool DrawMaterialInspector(const EngineMaterial& source, std::optional<MaterialInstance>& authored,
    const std::optional<MaterialInstance>* saved = nullptr) {
    ImGui::TextWrapped("%s", authored ? _SL("Material instance on this entity.") :
        source.fromGltf ? _SL("Using glTF factors. Editing affects this entity only.") :
            _SL("Using original shading. Editing creates an instance on this entity."));
    auto value = authored.value_or(MakeMaterialInstance(source));
    const auto savedValue = saved ? saved->value_or(MakeMaterialInstance(source)) : MaterialInstance{};
    const numeric_edit::BaselineScope baseline(value, saved ? &savedValue : nullptr);
    auto& p = value.properties;
    bool changed = false;
    const auto beginFields = [] {
        if (!ImGui::BeginTable("##MaterialFactors", 2, ImGuiTableFlags_SizingFixedFit)) return false;
        ImGui::TableSetupColumn("##Property", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("##Value", ImGuiTableColumnFlags_WidthStretch);
        return true;
    };
    const auto row = [](const char* name) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(_SL(name));
        ImGui::TableSetColumnIndex(1);
        ImGui::SetNextItemWidth(-1.0f);
    };
    constexpr auto clamp = ImGuiSliderFlags_AlwaysClamp;
    constexpr auto colorFlags = ImGuiColorEditFlags_Float | ImGuiColorEditFlags_DisplayRGB;
    if (beginFields()) {
        row("Base color");
        // Alpha and cutout behavior stay with the source mesh.
        changed |= numeric_edit::ColorEdit3("##BaseColor", &value.baseColorFactor.x, colorFlags);
        row("Metallic");
        changed |= numeric_edit::SliderFloat("##Metallic", &value.metallicFactor, 0, 1, "%.3f", clamp);
        row("Roughness");
        changed |= numeric_edit::SliderFloat("##Roughness", &value.roughnessFactor, 0, 1, "%.3f", clamp);
        ImGui::BeginDisabled(source.normalTexture < 0);
        row("Normal scale");
        changed |= numeric_edit::DragFloat("##NormalScale", &p.normalScale, 0.02f);
        ImGui::EndDisabled();
        ImGui::BeginDisabled(source.occlusionTexture < 0);
        row("AO strength");
        changed |= numeric_edit::SliderFloat("##AO", &p.occlusionStrength, 0, 1, "%.3f", clamp);
        ImGui::EndDisabled();
        row("Emission color");
        changed |= numeric_edit::ColorEdit3("##EmissionColor", &value.emissiveFactor.x, colorFlags | ImGuiColorEditFlags_HDR);
        row("Emission strength");
        changed |= numeric_edit::DragFloat("##Emission", &p.emissiveStrength, 0.05f, 0, FLT_MAX, "%.2f", clamp);
        row("IOR");
        changed |= numeric_edit::DragFloat("##IOR", &p.ior, 0.005f, 1, FLT_MAX, "%.3f", clamp);
        row("Specular strength");
        changed |= numeric_edit::SliderFloat("##Specular", &p.specularFactor, 0, 1, "%.3f", clamp);
        row("Specular color");
        changed |= numeric_edit::ColorEdit3("##SpecularColor", &p.specularColorFactor.x, colorFlags | ImGuiColorEditFlags_HDR);
        ImGui::EndTable();
    }
    ImGui::BeginDisabled(source.specularTexture < 0 && source.specularColorTexture < 0);
    changed |= ImGui::Checkbox(_SL("Use specular maps"), &p.useSpecularTextures);
    ImGui::EndDisabled();
    const bool hasMaps = source.clearcoatTexture >= 0 || source.clearcoatRoughnessTexture >= 0 ||
        source.clearcoatNormalTexture >= 0 || source.sheenColorTexture >= 0 || source.sheenRoughnessTexture >= 0 ||
        source.anisotropyTexture >= 0 || source.diffuseTransmissionTexture >= 0 ||
        source.diffuseTransmissionColorTexture >= 0 || source.heightTexture >= 0 || source.transmissionTexture >= 0 ||
        source.thicknessTexture >= 0 || source.iridescenceTexture >= 0 || source.iridescenceThicknessTexture >= 0;
    ImGui::BeginDisabled(!hasMaps);
    changed |= ImGui::Checkbox(_SL("Use extension maps"), &p.useExtensionTextures);
    ImGui::EndDisabled();

    // Each tree node provides its own ID scope. Labels stay left of the
    // editors so that even the narrow docked inspector can edit RGB values.
    const auto unit = [&](const char* label, const char* id, float& v) {
        row(label);
        changed |= numeric_edit::SliderFloat(id, &v, 0, 1, "%.3f", clamp);
    };
    const auto color = [&](const char* label, const char* id, glm::vec3& v) {
        row(label);
        changed |= numeric_edit::ColorEdit3(id, &v.x, colorFlags);
    };
    const auto group = [&](const char* label, auto controls, auto hint) {
        if (!ImGui::TreeNodeEx(label, ImGuiTreeNodeFlags_SpanAvailWidth, "%s", _SL(label))) return;
        if (beginFields()) {
            controls();
            ImGui::EndTable();
        }
        hint();
        ImGui::TreePop();
    };
    const auto noHint = [] {};
    group("Clear coat", [&] {
        unit("Coverage", "##Coat", p.clearcoatFactor);
        unit("Roughness", "##CoatRoughness", p.clearcoatRoughness);
        ImGui::BeginDisabled(!p.useExtensionTextures || source.clearcoatNormalTexture < 0);
        row("Normal scale");
        changed |= numeric_edit::DragFloat("##CoatNormal", &p.clearcoatNormalScale, 0.02f);
        ImGui::EndDisabled();
    }, noHint);
    group("Sheen", [&] {
        color("Fiber color", "##SheenColor", p.sheenColor);
        unit("Roughness", "##SheenRoughness", p.sheenRoughness);
    }, [&] {
        if (p.sheenColor == glm::vec3(0)) ImGui::TextWrapped("%s", _SL("Pick a non-black fiber color to enable sheen."));
    });
    group("Anisotropy", [&] {
        unit("Strength", "##Anisotropy", p.anisotropyStrength);
        row("Rotation (deg)");
        float degrees = glm::degrees(p.anisotropyRotation);
        const float savedDegrees = glm::degrees(savedValue.properties.anisotropyRotation);
        const numeric_edit::BaselineScope angleBaseline(degrees, saved ? &savedDegrees : nullptr);
        if (numeric_edit::DragFloat("##AnisotropyAngle", &degrees, 0.5f, 0, 0, "%.1f")) {
            p.anisotropyRotation = numeric_edit::WasRestored() && saved ? savedValue.properties.anisotropyRotation : glm::radians(degrees);
            changed = true;
        }
    }, noHint);
    group("Diffuse transmission", [&] {
        unit("Strength", "##DiffuseTransmission", p.diffuseTransmissionFactor);
        color("Tint", "##DiffuseTint", p.diffuseTransmissionColor);
    }, noHint);

    group("Parallax occlusion (POM)", [&] {
        row("Height map");
        const char* channels[]{_SL("Height R"), _SL("Base color R"), _SL("AO R"), _SL("Normal A"), _SL("Base color A")};
        changed |= ImGui::Combo("##HeightSource", &p.heightSource, channels, IM_ARRAYSIZE(channels));
        ImGui::BeginDisabled(!source.HasHeightSource(p));
        row("UV scale");
        changed |= numeric_edit::SliderFloat("##ParallaxScale", &p.parallaxScale, 0, 0.2f, "%.4f", clamp);
        row("Steps");
        changed |= numeric_edit::SliderInt("##ParallaxSteps", &p.parallaxSteps, 8, 64, "%d", clamp);
        ImGui::EndDisabled();
    }, [&] {
        if (!source.HasHeightSource(p)) ImGui::TextWrapped("%s", _SL("Height map unavailable. Choose an existing texture channel or enable extension maps."));
    });
    group("Glass / volume", [&] {
        unit("Transmission", "##Transmission", p.transmissionFactor);
        row("Thickness");
        changed |= numeric_edit::DragFloat("##Thickness", &p.thickness, 0.005f, 0, FLT_MAX, "%.4f", clamp);
        color("Absorption tint", "##AttenuationColor", p.attenuationColor);
        row("Attenuation dist.");
        changed |= numeric_edit::DragFloat("##AttenuationDistance", &p.attenuationDistance, 0.01f, 0, FLT_MAX, "%.4f", clamp);
    }, [] {
        ImGui::TextWrapped("%s", _SL("Glass uses the base IOR. Zero thickness gives a thin sheet. Zero distance disables absorption."));
    });
    group("Subsurface scattering", [&] {
        unit("Strength", "##Subsurface", p.subsurfaceFactor);
        color("Scatter tint", "##ScatterColor", p.subsurfaceColor);
        row("Radius (world)");
        changed |= numeric_edit::DragFloat("##ScatterRadius", &p.subsurfaceRadius, 0.001f, 0.00001f, FLT_MAX, "%.5f", clamp);
    }, noHint);
    group("Iridescence", [&] {
        unit("Strength", "##Iridescence", p.iridescenceFactor);
        row("Film IOR");
        changed |= numeric_edit::DragFloat("##FilmIor", &p.iridescenceIor, 0.005f, 1, FLT_MAX, "%.3f", clamp);
        ImGui::BeginDisabled(!p.useExtensionTextures || source.iridescenceThicknessTexture < 0);
        row("Min (nm)");
        if (numeric_edit::DragFloat("##FilmMin", &p.iridescenceThicknessMin, 1, 0, FLT_MAX, "%.1f", clamp)) {
            if (numeric_edit::WasRestored()) p.iridescenceThicknessMax = std::max(p.iridescenceThicknessMax, p.iridescenceThicknessMin);
            else p.iridescenceThicknessMin = std::min(p.iridescenceThicknessMin, p.iridescenceThicknessMax);
            changed = true;
        }
        ImGui::EndDisabled();
        row("Max (nm)");
        if (numeric_edit::DragFloat("##FilmMax", &p.iridescenceThicknessMax, 1, 0, FLT_MAX, "%.1f", clamp)) {
            p.iridescenceThicknessMin = std::min(p.iridescenceThicknessMin, p.iridescenceThicknessMax);
            changed = true;
        }
    }, [&] {
        if (!p.useExtensionTextures || source.iridescenceThicknessTexture < 0)
            ImGui::TextWrapped("%s", _SL("Without a thickness map, the film uses the maximum thickness."));
    });

    if (ImGui::Button(_SL("Apply all glTF factors"), ImVec2(-1, 0))) {
        value = MakeMaterialInstance(source, true);
        changed = true;
    }
    if (source.fromGltf && ImGui::Button(_SL("Apply legacy shading"), ImVec2(-1, 0))) {
        value = MakeMaterialInstance(source, false);
        changed = true;
    }
    ImGui::BeginDisabled(!authored);
    const bool reset = ImGui::Button(_SL("Restore original material"), ImVec2(-1, 0));
    ImGui::EndDisabled();
    if (reset) {
        authored.reset();
        return true;
    }
    if (!changed) return false;
    if (!value.Valid()) {
        ImGui::TextWrapped("%s", _SL("Material values are out of range."));
        return false;
    }
    authored = value;
    return true;
}
} // namespace engine
