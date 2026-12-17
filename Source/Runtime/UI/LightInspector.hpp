#pragma once
#include "NumericFields.hpp"
#include "../Renderer/RenderUtilities/light.hpp"
#include "../UserState/ShadowMapResolution.hpp"
#include "SwitchLanguage.hpp"
#include <imgui.h>
#include <string>

namespace engine {
inline void DrawShadowMapResolution(uint32_t& resolution) {
    ImGui::SeparatorText(_SL("Shadow map resolution"));
    const auto label = [](uint32_t size) {
        return std::to_string(size) + " x " + std::to_string(size);
    };
    const uint32_t selected = ValidatedShadowMapResolution(resolution);
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo("##ShadowMapResolution", label(selected).c_str())) {
        for (const uint32_t size : kShadowMapResolutions) {
            if (ImGui::Selectable(label(size).c_str(), size == selected)) resolution = size;
            if (size == selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", _SL("Each of the three directional cascades and the spotlight uses this resolution.\n"
            "Portal views can use lower resolutions. Smaller maps save GPU memory and soften shadow edges."));
}

inline bool DrawLightInspector(LightComponent& authored, bool activePrimary, bool& makePrimary,
    const LightComponent* saved = nullptr) {
    LightComponent light = authored;
    LightComponent baselineLight = saved ? *saved : LightComponent{};
    baselineLight.outerCutOff = std::max(baselineLight.outerCutOff, 0.01f);
    const numeric_edit::BaselineScope baseline(light, saved ? &baselineLight : nullptr);
    const auto label = [](const char* text, const char* id) { return std::string(_SL(text)) + "###Light" + id; };
    float labelWidth = 0;
    for (const char* text : {"Type", "Intensity", "Specular", "Range", "Ray Direction", "Inner Cone", "Outer Cone",
        "Shadow Distance", "First Split", "Second Split", "Shadow Strength", "Receiver Bias", "Filter Radius",
        "Cascade Blend", "Constant Bias", "Slope Bias", "Caster Padding", "Depth Padding"})
        labelWidth = std::max(labelWidth, ImGui::CalcTextSize(_SL(text)).x);
    ImGui::PushItemWidth(std::max(48.0f, ImGui::GetContentRegionAvail().x - labelWidth - ImGui::GetStyle().ItemInnerSpacing.x));
    ImGui::SeparatorText(_SL("Light"));
    const char* types[] = {_SL("Directional"), _SL("Point"), _SL("Spot")};
    int type = int(light.type);
    bool changed = ImGui::Combo(label("Type", "Type").c_str(), &type, types, 3);
    if (changed) {
        light.type = LightType(type);
        if (light.type != LightType::Directional) light.range = std::max(light.range, 0.001f);
        if (light.type == LightType::Spot) light.outerCutOff = std::max(light.outerCutOff, 0.01f);
        if (light.type != LightType::Directional) light.primaryDirectional = false;
    }
    changed |= numeric_edit::ColorEdit3(label("Color", "Color").c_str(), &light.color.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR);
    changed |= numeric_edit::DragFloat(label("Intensity", "Intensity").c_str(), &light.intensity, 0.1f, 0, 100000, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    changed |= numeric_edit::SliderFloat(label("Specular", "Specular").c_str(), &light.specularMultiplier, 0, 4, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    if (light.type != LightType::Directional)
        changed |= numeric_edit::DragFloat(label("Range", "Range").c_str(), &light.range, 0.1f, 0.001f, 100000, "%.2f m", ImGuiSliderFlags_AlwaysClamp);
    if (light.type != LightType::Point) {
        ImGui::TextWrapped("%s", _SL("Ray direction is local to the entity. Rotation affects lighting and shadows together."));
        if (numeric_edit::DragFloat3(label("Ray Direction", "Direction").c_str(), &light.direction.x, 0.01f, -1, 1, "%.3f", ImGuiSliderFlags_AlwaysClamp)) {
            if (!numeric_edit::WasRestored()) light.direction = NormalizeLightDirection(light.direction);
            changed = true;
        }
    }
    if (light.type == LightType::Spot) {
        changed |= numeric_edit::SliderFloat(label("Inner Cone", "InnerCone").c_str(), &light.innerCutOff, 0, light.outerCutOff, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
        if (numeric_edit::WasRestored()) light.outerCutOff = std::max(light.outerCutOff, light.innerCutOff);
        changed |= numeric_edit::SliderFloat(label("Outer Cone", "OuterCone").c_str(), &light.outerCutOff,
            std::max(light.innerCutOff, 0.01f), 89, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
        if (numeric_edit::WasRestored()) light.innerCutOff = std::min(light.innerCutOff, light.outerCutOff);
        changed |= ImGui::Checkbox(label("Cast Shadows", "Shadows").c_str(), &light.castsShadows);
    }
    if (light.type == LightType::Directional) {
        if (ImGui::RadioButton(label("Primary Directional Light", "Primary").c_str(), activePrimary) && !activePrimary) {
            light.primaryDirectional = true;
            makePrimary = changed = true;
        }
        ImGui::TextWrapped("%s", _SL("One primary directional light owns the cascade shadows. Other directional lights add illumination."));
        changed |= ImGui::Checkbox(label("Cast Shadows", "Shadows").c_str(), &light.castsShadows);
        ImGui::BeginDisabled(!light.castsShadows);
        auto& s = light.shadow;
        ImGui::SeparatorText(_SL("Directional Shadows"));
        changed |= numeric_edit::DragFloat(label("Shadow Distance", "Distance").c_str(), &s.distance, 1,
            s.secondSplit + 0.01f, 10000, "%.1f m", ImGuiSliderFlags_AlwaysClamp);
        if (numeric_edit::WasRestored() && s.secondSplit >= s.distance) {
            s.secondSplit = std::nextafter(s.distance, 0.0f);
            s.firstSplit = std::min(s.firstSplit, std::nextafter(s.secondSplit, 0.0f));
        }
        changed |= numeric_edit::DragFloat(label("First Split", "FirstSplit").c_str(), &s.firstSplit, 0.1f,
            0.01f, s.secondSplit - 0.01f, "%.1f m", ImGuiSliderFlags_AlwaysClamp);
        if (numeric_edit::WasRestored() && s.firstSplit >= s.secondSplit) {
            s.secondSplit = std::nextafter(s.firstSplit, 10000.0f);
            s.distance = std::max(s.distance, std::nextafter(s.secondSplit, 10000.0f));
        }
        changed |= numeric_edit::DragFloat(label("Second Split", "SecondSplit").c_str(), &s.secondSplit, 0.1f,
            s.firstSplit + 0.01f, s.distance - 0.01f, "%.1f m", ImGuiSliderFlags_AlwaysClamp);
        if (numeric_edit::WasRestored()) {
            s.firstSplit = std::min(s.firstSplit, std::nextafter(s.secondSplit, 0.0f));
            s.distance = std::max(s.distance, std::nextafter(s.secondSplit, 10000.0f));
        }
        changed |= numeric_edit::SliderFloat(label("Shadow Strength", "Strength").c_str(), &s.strength, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        changed |= numeric_edit::DragFloat(label("Receiver Bias", "ReceiverBias").c_str(), &s.receiverBias, 0.00001f, 0, 0.02f, "%.5f", ImGuiSliderFlags_AlwaysClamp);
        changed |= numeric_edit::SliderFloat(label("Filter Radius", "FilterRadius").c_str(), &s.filterRadius, 0, 10, "%.2f texels", ImGuiSliderFlags_AlwaysClamp);
        changed |= numeric_edit::SliderFloat(label("Cascade Blend", "Blend").c_str(), &s.blendFraction, 0, 0.5f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::TreeNode(label("Shadow Depth Settings", "DepthSettings").c_str())) {
            changed |= numeric_edit::DragFloat(label("Constant Bias", "ConstantBias").c_str(), &s.constantBias, 0.01f, 0, 20, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            changed |= numeric_edit::DragFloat(label("Slope Bias", "SlopeBias").c_str(), &s.slopeBias, 0.01f, 0, 20, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            changed |= numeric_edit::DragFloat(label("Caster Padding", "CasterPadding").c_str(), &s.casterPadding, 1, 0, 10000, "%.1f m", ImGuiSliderFlags_AlwaysClamp);
            changed |= numeric_edit::DragFloat(label("Depth Padding", "DepthPadding").c_str(), &s.depthPadding, 1, 0.01f, 10000, "%.1f m", ImGuiSliderFlags_AlwaysClamp);
            ImGui::TreePop();
        }
        ImGui::EndDisabled();
    }
    if (light.type != LightType::Point)
        ImGui::TextWrapped("%s", _SL("Set shadow map resolution in Render Settings."));
    ImGui::PopItemWidth();
    if (!changed || !light.IsValid()) return false;
    authored = light;
    return true;
}
} // namespace engine
