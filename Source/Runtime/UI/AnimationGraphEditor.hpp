#pragma once
#include "../Animation/AnimationSystem.hpp"
#include "SwitchLanguage.hpp"
#include <imgui.h>
#include "ThirdParty/imgui/misc/cpp/imgui_stdlib.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <vector>

namespace engine::animation_editor {

inline bool ValidName(const std::string& s) {
    return s.size() <= 1024 && s.find_first_not_of(" \t\r\n") != std::string::npos;
}

inline std::string ClipName(const SkeletonAsset& asset, int index) {
    if (index < 0 || index >= static_cast<int>(asset.clips.size())) return _SL("Rest pose");
    return std::format("[{}] {}", index, asset.clips[index].name);
}

inline bool ClipCombo(const char* label, const SkeletonAsset& asset, int& index, bool allowRest = false) {
    bool changed = false;
    if (ImGui::BeginCombo(label, ClipName(asset, index).c_str())) {
        for (int i = allowRest ? -1 : 0; i < static_cast<int>(asset.clips.size()); ++i) {
            ImGui::PushID(i);
            if (ImGui::Selectable(ClipName(asset, i).c_str(), index == i)) {
                index = i;
                changed = true;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return changed;
}

inline bool NameCombo(const char* label, const Animator& a, std::string& current, bool parameters) {
    bool changed = false;
    if (ImGui::BeginCombo(label, current.c_str())) {
        auto item = [&](const std::string& name) {
            if (ImGui::Selectable(name.c_str(), current == name)) {
                current = name;
                changed = true;
            }
        };
        if (parameters) {
            for (auto& [name, value] : a.parameters) item(name);
        } else {
            for (auto& state : a.states) item(state.name);
        }
        ImGui::EndCombo();
    }
    return changed;
}

inline bool ParameterInUse(const Animator& a, const std::string& key) {
    for (auto& state : a.states)
        if (!state.blendTree.empty() && state.blendParameter == key) return true;
    for (auto& t : a.transitions)
        for (auto& c : t.conditions) if (c.parameter == key) return true;
    return false;
}

// Preview parameter changes drive the temporary controller. Structural edits
// always target the authored graph, and invalidate that preview after the UI pass.
inline bool Parameters(Animator& a, Animator& live, std::string& newName) {
    ImGui::SeparatorText(&a == &live ? _SL("Parameters") : _SL("Preview parameters"));
    for (auto& [name, value] : a.parameters) {
        ImGui::PushID(name.c_str());
        float& displayed = &a == &live ? value : live.parameters.try_emplace(name, value).first->second;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8);
        ImGui::DragFloat("##value", &displayed, 0.01f);
        ImGui::SameLine();
        const bool inUse = ParameterInUse(a, name);
        ImGui::BeginDisabled(inUse);
        const bool remove = ImGui::SmallButton(_SL("Remove"));
        ImGui::EndDisabled();
        if (inUse && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", _SL("Referenced by a blend tree or transition."));
        ImGui::SameLine();
        ImGui::TextUnformatted(name.c_str());
        ImGui::PopID();
        if (remove) { a.parameters.erase(name); return true; }
    }
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .5f);
    ImGui::InputTextWithHint("##newParameter", _SL("Parameter name"), &newName);
    ImGui::SameLine();
    ImGui::BeginDisabled(!ValidName(newName) || a.parameters.contains(newName));
    const bool add = ImGui::Button(_SL("Add parameter"));
    ImGui::EndDisabled();
    if (add) { a.SetParameter(newName, 0.f); newName.clear(); }
    return add;
}

inline bool BlendTree(AnimatorState& state, const Animator& a, const SkeletonAsset& asset) {
    bool changed = false;
    auto& points = state.blendTree;
    if (points.empty()) {
        changed |= ClipCombo(_SL("Clip"), asset, state.animIndex);
        ImGui::BeginDisabled(a.parameters.empty());
        if (ImGui::Button(_SL("Create 1D blend tree"))) {
            state.blendParameter = a.parameters.begin()->first;
            points.push_back({0.f, state.animIndex});
            points.push_back({1.f, (state.animIndex + 1) % static_cast<int>(asset.clips.size())});
            changed = true;
        }
        ImGui::EndDisabled();
        if (a.parameters.empty()) ImGui::TextDisabled("%s", _SL("Add a parameter first."));
        return changed;
    }
    changed |= NameCombo(_SL("Blend parameter"), a, state.blendParameter, true);
    for (int i = 0; i < static_cast<int>(points.size()); ++i) {
        ImGui::PushID(i);
        auto& point = points[i];
        // Keep strictly increasing thresholds even when typing a value directly.
        float t = point.threshold;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .24f);
        if (ImGui::DragFloat("##threshold", &t, .01f) && std::isfinite(t) &&
            (i == 0 || t > points[i-1].threshold) &&
            (i + 1 == points.size() || t < points[i+1].threshold)) {
            point.threshold = t;
            changed = true;
        }
        ImGui::SetItemTooltip("%s", _SL("Threshold (ascending)"));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .72f);
        changed |= ClipCombo("##sample", asset, point.animIndex);
        ImGui::SameLine();
        const bool remove = ImGui::SmallButton(_SL("Remove"));
        ImGui::PopID();
        if (remove) {
            if (points.size() == 1) state.animIndex = point.animIndex;
            points.erase(points.begin() + i);
            if (points.empty()) state.blendParameter.clear();
            changed = true;
            break;
        }
    }
    if (!points.empty()) {
        if (changed) state.animIndex = points.front().animIndex;
        if (ImGui::Button(_SL("Add blend point"))) {
            const float next = points.back().threshold + 1.f;
            if (next > points.back().threshold && std::isfinite(next)) {
                points.push_back({next, points.back().animIndex});
                changed = true;
            }
        }
    }
    return changed;
}

inline bool States(Animator& a, const SkeletonAsset& asset, std::string& newName) {
    ImGui::SeparatorText(_SL("States"));
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .5f);
    ImGui::InputTextWithHint("##state", _SL("State name"), &newName);
    ImGui::SameLine();
    const auto used = [&](const std::string& name) {
        return std::ranges::any_of(a.states, [&](const auto& s) { return s.name == name; });
    };
    bool changed = false;
    ImGui::BeginDisabled(!ValidName(newName) || used(newName));
    if (ImGui::Button(_SL("Add state"))) {
        AnimatorState s;
        s.name = newName;
        s.animIndex = std::max(0, a.animIndex);
        a.states.push_back(std::move(s));
        newName.clear();
        changed = true;
    }
    ImGui::EndDisabled();
    for (int i = 0; i < static_cast<int>(a.states.size()); ++i) {
        auto& s = a.states[i];
        ImGui::PushID(i);
        const auto label = std::format("{}   {}###stateSettings", s.name,
            s.blendTree.empty() ? ClipName(asset, s.animIndex) : _SL("1D blend tree"));
        bool remove = false;
        if (ImGui::TreeNode(label.c_str())) {
            std::string name = s.name;
            if (ImGui::InputText(_SL("State name"), &name) && ValidName(name) && !used(name)) {
                for (auto& t : a.transitions) {
                    if (t.from == s.name) t.from = name;
                    if (t.to == s.name) t.to = name;
                }
                if (a.currentState == s.name) a.currentState = name;
                s.name = name;
                changed = true;
            }
            bool updated = ImGui::Checkbox(_SL("Loop"), &s.looping);
            updated |= BlendTree(s, a, asset);
            if (updated && a.currentState == s.name) {
                a.animIndex = s.blendTree.empty() ? s.animIndex : s.blendTree.front().animIndex;
                a.looping = s.looping;
                a.Rewind(asset.clips);
            }
            changed |= updated;
            remove = ImGui::Button(_SL("Remove state and linked transitions"));
            ImGui::TreePop();
        }
        ImGui::PopID();
        if (remove) {
            if (a.currentState == s.name) { a.currentState.clear(); a.ResetTransient(); }
            std::erase_if(a.transitions, [&](auto& t) { return t.from == s.name || t.to == s.name; });
            a.states.erase(a.states.begin() + i);
            return true;
        }
    }
    return changed;
}

inline bool Conditions(AnimatorTransition& t, const Animator& a) {
    bool changed = false;
    constexpr const char* operations[] = {"<", "<=", "==", "!=", ">=", ">"};
    for (int j = 0; j < static_cast<int>(t.conditions.size()); ++j) {
        ImGui::PushID(j);
        auto& c = t.conditions[j];
        const float w = ImGui::GetContentRegionAvail().x;
        ImGui::SetNextItemWidth(w * .33f);
        changed |= NameCombo("##parameter", a, c.parameter, true);
        ImGui::SameLine();
        int op = static_cast<int>(c.comparison);
        ImGui::SetNextItemWidth(w * .16f);
        if (ImGui::Combo("##op", &op, operations, IM_ARRAYSIZE(operations))) {
            c.comparison = static_cast<AnimatorCompare>(op);
            changed = true;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(w * .22f);
        changed |= ImGui::DragFloat("##value", &c.value, .01f);
        ImGui::SameLine();
        const bool remove = ImGui::SmallButton(_SL("Remove"));
        ImGui::PopID();
        if (remove) { t.conditions.erase(t.conditions.begin() + j); return true; }
    }
    if (t.conditions.empty()) ImGui::TextDisabled("%s", _SL("Unconditional transition"));
    ImGui::BeginDisabled(a.parameters.empty());
    if (ImGui::Button(_SL("Add condition"))) {
        t.conditions.push_back({a.parameters.begin()->first, AnimatorCompare::Greater, 0.f});
        changed = true;
    }
    ImGui::EndDisabled();
    return changed;
}

inline bool Transitions(Animator& a) {
    ImGui::SeparatorText(_SL("Transitions"));
    if (a.states.size() < 2) {
        ImGui::TextDisabled("%s", _SL("Create at least two states."));
        return false;
    }
    bool changed = false;
    if (ImGui::Button(_SL("Add transition"))) {
        AnimatorTransition t{a.states[0].name, a.states[1].name, .2f, {}};
        a.transitions.push_back(std::move(t));
        changed = true;
    }
    ImGui::TextWrapped("%s", _SL("The first matching transition wins. All its conditions must pass."));
    for (int i = 0; i < static_cast<int>(a.transitions.size()); ++i) {
        auto& t = a.transitions[i];
        ImGui::PushID(i);
        const auto label = std::format("{}. {}  ->  {}###transition", i + 1, t.from, t.to);
        bool remove = false, promote = false;
        if (ImGui::TreeNode(label.c_str())) {
            changed |= NameCombo(_SL("From state"), a, t.from, false);
            changed |= NameCombo(_SL("To state"), a, t.to, false);
            changed |= ImGui::DragFloat(_SL("Fade (s)"), &t.fadeSeconds, .01f, 0.f, 60.f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            changed |= Conditions(t, a);
            ImGui::BeginDisabled(i == 0);
            promote = ImGui::Button(_SL("Move up"));
            ImGui::EndDisabled();
            ImGui::SameLine();
            remove = ImGui::Button(_SL("Remove transition"));
            ImGui::TreePop();
        }
        ImGui::PopID();
        if (remove) { a.transitions.erase(a.transitions.begin() + i); return true; }
        if (promote) { std::swap(t, a.transitions[i-1]); return true; }
    }
    return changed;
}
} // namespace engine::animation_editor
