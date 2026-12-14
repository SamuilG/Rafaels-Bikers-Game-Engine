#pragma once

#include "../Scene/model_loader/engine_model.hpp"
#include "SwitchLanguage.hpp"
#include <imgui.h>
#include <cfloat>
#include <optional>

namespace engine {
inline bool DrawMaterialInspector(const EngineMaterial& source, std::optional<MaterialInstance>& authored) {
    ImGui::TextWrapped("%s", authored ? _SL("Material instance on this entity.") :
        _SL("Using original shading. Editing creates an instance on this entity."));
    auto value = authored.value_or(MakeMaterialInstance(source));
    auto& p = value.properties;
    bool changed = false;
    if (ImGui::BeginTable("##MaterialFactors", 2, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("##Property", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("##Value", ImGuiTableColumnFlags_WidthStretch);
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
        row("Base color");
        // Alpha and cutout behavior stay with the source mesh.
        changed |= ImGui::ColorEdit3("##BaseColor", &value.baseColorFactor.x, colorFlags);
        row("Metallic");
        changed |= ImGui::SliderFloat("##Metallic", &value.metallicFactor, 0, 1, "%.3f", clamp);
        row("Roughness");
        changed |= ImGui::SliderFloat("##Roughness", &value.roughnessFactor, 0, 1, "%.3f", clamp);
        ImGui::BeginDisabled(source.normalTexture < 0);
        row("Normal scale");
        changed |= ImGui::DragFloat("##NormalScale", &p.normalScale, 0.02f);
        ImGui::EndDisabled();
        ImGui::BeginDisabled(source.occlusionTexture < 0);
        row("AO strength");
        changed |= ImGui::SliderFloat("##AO", &p.occlusionStrength, 0, 1, "%.3f", clamp);
        ImGui::EndDisabled();
        row("Emission color");
        changed |= ImGui::ColorEdit3("##EmissionColor", &value.emissiveFactor.x, colorFlags | ImGuiColorEditFlags_HDR);
        row("Emission strength");
        changed |= ImGui::DragFloat("##Emission", &p.emissiveStrength, 0.05f, 0, FLT_MAX, "%.2f", clamp);
        row("IOR");
        changed |= ImGui::DragFloat("##IOR", &p.ior, 0.005f, 1, FLT_MAX, "%.3f", clamp);
        row("Specular strength");
        changed |= ImGui::SliderFloat("##Specular", &p.specularFactor, 0, 1, "%.3f", clamp);
        row("Specular color");
        changed |= ImGui::ColorEdit3("##SpecularColor", &p.specularColorFactor.x, colorFlags | ImGuiColorEditFlags_HDR);
        ImGui::EndTable();
    }
    ImGui::BeginDisabled(source.specularTexture < 0 && source.specularColorTexture < 0);
    changed |= ImGui::Checkbox(_SL("Use specular maps"), &p.useSpecularTextures);
    ImGui::EndDisabled();
    if (ImGui::Button(_SL("Apply all glTF factors"), ImVec2(-1, 0))) {
        value = MakeMaterialInstance(source, true);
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
