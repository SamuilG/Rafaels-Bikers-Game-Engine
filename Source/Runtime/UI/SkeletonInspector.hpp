#pragma once
#include "../Animation/Skeleton.hpp"
#include "CameraGizmoGeometry.hpp"
#include "EditorTheme.hpp"
#include "SwitchLanguage.hpp"
#include <glm/gtc/type_ptr.hpp>
#include <format>
#include <string>

namespace engine::animation_editor {

inline std::string NodeLabel(const SkeletonAsset& asset, int index) {
    if (!asset.Valid(index)) return _SL("None");
    return std::format("[{}] {}", index, asset.nodes[index].name);
}

inline int Parent(const SkeletonAsset& asset, int index) {
    return asset.Valid(index) ? asset.nodes[index].parentIndex : -1;
}

inline bool NodeCombo(const char* label, const SkeletonAsset& asset, int& node,
                      bool optional = false, bool chainEnd = false) {
    bool changed = false;
    if (ImGui::BeginCombo(label, NodeLabel(asset, node).c_str(), ImGuiComboFlags_HeightLarge)) {
        for (int i = optional ? -1 : 0; i < static_cast<int>(asset.nodes.size()); ++i) {
            if (chainEnd && !asset.Valid(Parent(asset, Parent(asset, i)))) continue;
            ImGui::PushID(i);
            if (ImGui::Selectable(NodeLabel(asset, i).c_str(), node == i)) {
                node = i;
                changed = true;
            }
            if (node == i) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return changed;
}

// Select the tip once. The direct parent links then define a valid chain,
// and the initial target and pole reproduce its current pose.
inline void BindChain(TwoBoneIK& c, int tip, const SkeletonInstance& rig, const glm::mat4& world) {
    c.end = tip;
    c.mid = Parent(*rig.asset, c.end);
    c.root = Parent(*rig.asset, c.mid);
    if (!rig.asset->Valid(c.root) || rig.globals.size() != rig.asset->nodes.size()) {
        c.enabled = false;
        return;
    }
    const glm::mat4 space = c.worldSpace ? world : glm::mat4(1);
    c.target = glm::vec3(space * rig.globals[c.end][3]);
    c.pole = glm::vec3(space * rig.globals[c.mid][3]);
}

inline void DrawRig(SkeletonInstance& rig, const glm::mat4& world, int& node) {
    auto& asset = *rig.asset;
    if (asset.nodes.empty()) return;
    if (!asset.Valid(node)) node = 0;
    NodeCombo(_SL("Selected node"), asset, node);
    ImGui::TextDisabled("%s   %s", _SL("Parent"), NodeLabel(asset, Parent(asset, node)).c_str());
    if (node < static_cast<int>(rig.globals.size())) {
        const auto p = world * rig.globals[node][3];
        ImGui::Text("%s   %.3f   %.3f   %.3f", _SL("World position"), p.x, p.y, p.z);
    }

    ImGui::SeparatorText(_SL("Two-bone IK"));
    auto validEnd = [&](int i) { return asset.Valid(Parent(asset, Parent(asset, i))); };
    ImGui::BeginDisabled(!validEnd(node));
    if (ImGui::Button(_SL("Add chain ending here"))) {
        BindChain(rig.chains.emplace_back(), node, rig, world);
        rig.showSkeleton = true;
    }
    ImGui::EndDisabled();
    if (!validEnd(node)) ImGui::TextDisabled("%s", _SL("Select a node with two ancestors."));
    for (int i = 0; i < static_cast<int>(rig.chains.size()); ++i) {
        auto& c = rig.chains[i];
        ImGui::PushID(i);
        bool remove = false;
        const auto title = std::format("{}  ->  {}  ->  {}###ik", NodeLabel(asset, c.root),
            NodeLabel(asset, c.mid), NodeLabel(asset, c.end));
        if (ImGui::TreeNode(title.c_str())) {
            if (NodeCombo(_SL("End node"), asset, c.end, false, true))
                BindChain(c, c.end, rig, world);
            ImGui::BeginDisabled(!validEnd(c.end) || c.mid != Parent(asset, c.end) || c.root != Parent(asset, c.mid));
            ImGui::Checkbox(_SL("Enabled"), &c.enabled);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::Checkbox(_SL("Stretch"), &c.stretch);
            ImGui::SameLine();
            ImGui::BeginDisabled(std::abs(glm::determinant(world)) < 1e-10f);
            if (ImGui::Checkbox(_SL("World space"), &c.worldSpace)) {
                const auto transform = c.worldSpace ? world : glm::inverse(world);
                c.target = glm::vec3(transform * glm::vec4(c.target, 1));
                c.pole = glm::vec3(transform * glm::vec4(c.pole, 1));
            }
            ImGui::EndDisabled();
            ImGui::DragFloat3(_SL("Target"), glm::value_ptr(c.target), .005f, -1e8f, 1e8f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::DragFloat3(_SL("Pole"), glm::value_ptr(c.pole), .005f, -1e8f, 1e8f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SliderFloat(_SL("Weight"), &c.weight, 0.f, 1.f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            remove = ImGui::Button(_SL("Remove chain"));
            ImGui::TreePop();
        }
        ImGui::PopID();
        if (remove) { rig.chains.erase(rig.chains.begin() + i); break; }
    }

    ImGui::SeparatorText(_SL("Rotation limits"));
    ImGui::TextDisabled("%s", _SL("XYZ degrees relative to the rest pose"));
    if (ImGui::Button(_SL("Limit selected node"))) rig.constraints.emplace_back().node = node;
    for (int i = 0; i < static_cast<int>(rig.constraints.size()); ++i) {
        auto& c = rig.constraints[i];
        ImGui::PushID(i);
        bool remove = false;
        const auto title = NodeLabel(asset, c.node) + "###limit";
        if (ImGui::TreeNode(title.c_str())) {
            NodeCombo(_SL("Node"), asset, c.node);
            ImGui::BeginDisabled(!asset.Valid(c.node));
            ImGui::Checkbox(_SL("Enabled"), &c.enabled);
            ImGui::EndDisabled();
            if (ImGui::DragFloat3(_SL("Minimum"), glm::value_ptr(c.minDegrees), .5f,
                                  -180.f, 180.f, "%.1f", ImGuiSliderFlags_AlwaysClamp))
                c.minDegrees = glm::min(c.minDegrees, c.maxDegrees);
            if (ImGui::DragFloat3(_SL("Maximum"), glm::value_ptr(c.maxDegrees), .5f,
                                  -180.f, 180.f, "%.1f", ImGuiSliderFlags_AlwaysClamp))
                c.maxDegrees = glm::max(c.minDegrees, c.maxDegrees);
            remove = ImGui::Button(_SL("Remove limit"));
            ImGui::TreePop();
        }
        ImGui::PopID();
        if (remove) { rig.constraints.erase(rig.constraints.begin() + i); break; }
    }
}

inline void DrawSkeleton(const SkeletonInstance& rig, int selected, const glm::mat4& world,
                         const glm::mat4& vp, ImVec2 origin, ImVec2 size) {
    using namespace editor_theme;
    const auto& asset = *rig.asset;
    if (rig.globals.size() != asset.nodes.size()) return;
    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(origin, {origin.x + size.x, origin.y + size.y}, true);
    auto pixel = [&](glm::vec2 ndc) {
        return ImVec2(origin.x + (ndc.x + 1.f) * size.x * .5f, origin.y + (1.f - ndc.y) * size.y * .5f);
    };
    auto position = [&](int i) { return glm::vec3(world * rig.globals[i][3]); };
    auto line = [&](glm::vec3 a, glm::vec3 b, unsigned color) {
        glm::vec2 p, q;
        if (!editor_camera_gizmo::ProjectSegment(vp, a, b, p, q)) return;
        draw->AddLine(pixel(p), pixel(q), ColorU32(kText, .85f), 4.f);
        draw->AddLine(pixel(p), pixel(q), ColorU32(color), 2.f);
    };
    for (const auto& skin : asset.skins) {
        for (int j : skin.joints) {
            const int parent = Parent(asset, j);
            if (asset.Valid(parent)) line(position(j), position(parent), j == selected ? kAxisX : kAxisZ);
            if (!asset.Valid(j)) continue;
            if (auto p = editor_camera_gizmo::ProjectPoint(vp, position(j))) {
                draw->AddCircleFilled(pixel(*p), 3.f, ColorU32(kPaper));
                draw->AddCircle(pixel(*p), 3.f, ColorU32(kBorder));
            }
        }
    }
    for (const auto& c : rig.chains) {
        if (!c.enabled || !asset.Valid(c.end) || !asset.Valid(c.mid)) continue;
        auto point = [&](glm::vec3 v) { return c.worldSpace ? v : glm::vec3(world * glm::vec4(v, 1)); };
        line(position(c.end), point(c.target), kAxisY);
        line(position(c.mid), point(c.pole), kAxisX);
        if (auto p = editor_camera_gizmo::ProjectPoint(vp, point(c.target)))
            draw->AddCircle(pixel(*p), 6.f, ColorU32(kAxisY), 0, 2.f);
        if (auto p = editor_camera_gizmo::ProjectPoint(vp, point(c.pole)))
            draw->AddCircle(pixel(*p), 5.f, ColorU32(kAxisX), 0, 2.f);
    }
    if (asset.Valid(selected)) {
        if (auto p = editor_camera_gizmo::ProjectPoint(vp, position(selected))) {
            const auto center = pixel(*p);
            draw->AddCircleFilled(center, 5.f, ColorU32(kAxisX));
            const std::string label = NodeLabel(asset, selected);
            draw->AddText({center.x + 9, center.y + 1}, ColorU32(kText), label.c_str());
            draw->AddText({center.x + 8, center.y}, ColorU32(kPaper), label.c_str());
        }
    }
    draw->PopClipRect();
}
} // namespace engine::animation_editor
