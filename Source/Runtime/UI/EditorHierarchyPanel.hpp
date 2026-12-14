#pragma once

#include "../Scene/EditorSceneAdapter.hpp"
#include <imgui.h>
#include <unordered_set>
#include <array>
#include <cstdio>

namespace engine::editor_hierarchy {
inline constexpr const char* kRenamePopup = "Rename Group###HierarchyRename";
struct InteractionState {
    using Id = flecs::entity_t;
    std::weak_ptr<const EditorHierarchyIndex> owner;
    uint64_t revision = 0;
    std::unordered_set<Id> expanded, selected;
    std::vector<Id> visibleOrder, checkedSelection;
    std::vector<int> depth;
    bool rowsDirty = true, canGroup = false;
    std::string disabledReason;
    flecs::entity_t lastPrimary = 0, renameId = 0, plainClick = 0;
    std::array<char, 1024> name{};
    bool focusName = false, draggingSelection = false;
    std::string renameError;

    void UpdateGrouping(EditorSceneAdapter& scene, bool changed) {
        const auto& ids = scene.SelectedIds();
        if (!changed && ids == checkedSelection) return;
        checkedSelection = ids;
        selected.clear();
        selected.insert(ids.begin(), ids.end());
        canGroup = !ids.empty() && scene.CanReparent(ids);
        disabledReason = ids.empty() ? "Select entities to group or reparent." : scene.Error();
    }

    void AppendRows(const EditorHierarchyIndex& index, Id parent, int level) {
        const auto found = index.children.find(parent);
        if (found == index.children.end()) return;
        for (auto id : found->second) {
            visibleOrder.push_back(id);
            depth.push_back(level);
            if (expanded.contains(id)) AppendRows(index, id, level + 1);
        }
    }
};
// Called inside the hierarchy window. Resource drops remain owned by EngineUi.
inline std::string Draw(EditorSceneAdapter& scene) {
    static InteractionState state;
    const auto index = scene.Hierarchy();
    if (!index) return {};
    if (state.owner.lock() != index) { state = {}; state.owner = index; }
    const bool changed = state.revision != index->revision;
    if (changed) {
        state.revision = index->revision;
        state.rowsDirty = true;
        std::erase_if(state.expanded, [&](auto id) { return !scene.IsAlive(id); });
    }
    state.UpdateGrouping(scene, changed);
    std::string error;
    const bool canGroup = state.canGroup;
    enum class Action { None, New, Group, Ungroup, Reparent, ImportGroup, Rename };
    Action action = Action::None;
    flecs::entity_t subject = 0, parent = 0;
    std::vector<flecs::entity_t> move;
    if (ImGui::Button("New Group")) action = Action::New;
    ImGui::SameLine();
    ImGui::BeginDisabled(!canGroup);
    if (ImGui::Button("Group")) action = Action::Group;
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", canGroup ? "Group selection (Ctrl+G). Ctrl+click selects multiple entities." : state.disabledReason.c_str());
    const bool shortcuts = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive() &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    if (shortcuts && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_G, false)) {
        if (ImGui::GetIO().KeyShift) { action = Action::Ungroup; subject = scene.Selection(); }
        else if (canGroup) action = Action::Group;
    }
    if (shortcuts && !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyAlt &&
        ImGui::IsKeyPressed(ImGuiKey_F2, false) && scene_hierarchy::IsGroup(scene.SelectedEntity())) {
        action = Action::Rename; subject = scene.Selection();
    }
    ImGui::TextDisabled("Ctrl: toggle | Shift: range");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ctrl+click: toggle selection\nShift+click: select a visible range\nCtrl+Shift+click: add a range\nF2: rename selected group");
    if ((changed || state.lastPrimary != scene.Selection()) && scene.IsAlive(scene.Selection())) {
        auto ancestor = scene.SelectedEntity().parent();
        while (IsEntityAlive(ancestor)) {
            if (state.expanded.insert(ancestor.id()).second) state.rowsDirty = true;
            ancestor = ancestor.parent();
        }
    }
    state.lastPrimary = scene.Selection();
    flecs::entity_t rangeTarget = 0;
    bool additiveRange = false;
    if (ImGui::BeginChild("EntityList", ImVec2(0, 0), ImGuiChildFlags_Borders)) {
        // Range selection needs the entire expanded order, but only submit
        // ImGui items for rows on screen. Reflatten after a toggle next frame.
        if (state.rowsDirty) {
            state.visibleOrder.clear();
            state.depth.clear();
            state.AppendRows(*index, 0, 0);
            state.rowsDirty = false;
        }
        ImGuiListClipper clip;
        clip.Begin(static_cast<int>(state.visibleOrder.size()), ImGui::GetTextLineHeightWithSpacing());
        while (clip.Step()) for (int row = clip.DisplayStart; row < clip.DisplayEnd; ++row) {
            const auto id = state.visibleOrder[row];
            const auto entity = scene.Scene()->get_world().entity(id);
            const bool hasChildren = index->children.contains(id);
            auto flags = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnArrow |
                ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_NoTreePushOnOpen;
            if (!hasChildren) flags |= ImGuiTreeNodeFlags_Leaf;
            if (state.selected.contains(id)) flags |= ImGuiTreeNodeFlags_Selected;
            const float indent = state.depth[row] * ImGui::GetStyle().IndentSpacing;
            if (indent > 0) ImGui::Indent(indent);
            ImGui::PushID(reinterpret_cast<void*>(static_cast<uintptr_t>(id)));
            if (hasChildren) ImGui::SetNextItemOpen(state.expanded.contains(id), ImGuiCond_Always);
            const auto name = entity.name();
            const bool open = ImGui::TreeNodeEx("Node", flags, "%s", name.size() ?
                name.c_str() : ("ID: " + std::to_string(id)).c_str());
            if (hasChildren && ImGui::IsItemToggledOpen()) {
                if (open) state.expanded.insert(id);
                else state.expanded.erase(id);
                state.rowsDirty = true;
            }
            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
                if (ImGui::GetIO().KeyShift) { rangeTarget = id; additiveRange = ImGui::GetIO().KeyCtrl; }
                else if (!ImGui::GetIO().KeyCtrl && state.selected.contains(id) && state.selected.size() > 1) {
                    state.plainClick = id;
                    state.draggingSelection = false;
                } else
                    scene.Select(id, ImGui::GetIO().KeyCtrl);
            }
            if (ImGui::BeginDragDropSource()) {
                state.draggingSelection = true;
                if (!scene.IsSelected(id)) scene.Select(id);
                ImGui::SetDragDropPayload("SCENE_HIERARCHY_ENTITY", &id, sizeof(id));
                ImGui::Text("Move %zu selected entities", scene.SelectedIds().size());
                ImGui::EndDragDropSource();
            }
            if (ImGui::BeginDragDropTarget()) {
                if (const auto* payload = ImGui::AcceptDragDropPayload("SCENE_HIERARCHY_ENTITY")) {
                    action = Action::Reparent; parent = id;
                    move = scene.SelectedIds();
                }
                ImGui::EndDragDropTarget();
            }
            if (ImGui::BeginPopupContextItem("EntityActions")) {
                if (!state.selected.contains(id)) { scene.Select(id); state.UpdateGrouping(scene, false); }
                const bool group = scene_hierarchy::IsGroup(entity);
                if (ImGui::MenuItem("Rename Group", "F2", false, group)) { action = Action::Rename; subject = id; }
                if (ImGui::MenuItem("Group selection", "Ctrl+G", false, state.canGroup)) action = Action::Group;
                if (ImGui::MenuItem("Ungroup", "Ctrl+Shift+G", false, group)) { action = Action::Ungroup; subject = id; }
                if (ImGui::MenuItem("Move to scene root", nullptr, false, entity.parent().id() != 0)) {
                    action = Action::Reparent; parent = 0; move = scene.SelectedIds();
                }
                if (ImGui::MenuItem("Group imported model", nullptr, false, entity.has<ModelPartSource>())) {
                    action = Action::ImportGroup; subject = id;
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
            if (indent > 0) ImGui::Unindent(indent);
        }
    }
    ImGui::EndChild();
    // Build the complete expanded-row order before applying a range. Descendants
    // of collapsed groups are omitted, including when the anchor was collapsed.
    if (rangeTarget) scene.SelectRange(rangeTarget, state.visibleOrder, additiveRange);
    // Keep a multi-selection while dragging. A plain click without a drag
    // collapses it on release and establishes a new Shift-range anchor.
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        if (state.plainClick && !state.draggingSelection) scene.Select(state.plainClick);
        state.plainClick = 0;
        state.draggingSelection = false;
    } else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        state.plainClick = 0;
        state.draggingSelection = false;
    }
    // A drop on empty list space detaches the selection to the scene root.
    if (ImGui::BeginDragDropTarget()) {
        if (ImGui::AcceptDragDropPayload("SCENE_HIERARCHY_ENTITY")) {
            action = Action::Reparent; parent = 0; move = scene.SelectedIds();
        }
        ImGui::EndDragDropTarget();
    }
    switch (action) {
    case Action::New: scene.CreateGroup(); break;
    case Action::Group: if (!IsEntityAlive(scene.CreateGroup(scene.SelectedIds()))) error = scene.Error(); break;
    case Action::Ungroup: if (!scene.Ungroup(subject)) error = scene.Error(); break;
    case Action::Reparent: if (!scene.Reparent(move, parent)) error = scene.Error(); break;
    case Action::ImportGroup: if (!IsEntityAlive(scene.GroupImportedModel(subject))) error = scene.Error(); break;
    case Action::Rename:
        state.renameId = subject;
        state.focusName = true;
        state.renameError.clear();
        std::snprintf(state.name.data(), state.name.size(), "%s", scene.Inspect(subject).name.c_str());
        ImGui::OpenPopup(kRenamePopup);
        break;
    default: break;
    }
    if (ImGui::BeginPopupModal(kRenamePopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!scene.IsAlive(state.renameId)) ImGui::CloseCurrentPopup();
        else {
            if (state.focusName) { ImGui::SetKeyboardFocusHere(); state.focusName = false; }
            ImGui::SetNextItemWidth(300);
            const bool entered = ImGui::InputText("Name", state.name.data(), state.name.size(),
                ImGuiInputTextFlags_AutoSelectAll | ImGuiInputTextFlags_EnterReturnsTrue);
            if (!state.renameError.empty()) ImGui::TextWrapped("%s", state.renameError.c_str());
            const bool save = ImGui::Button("Rename");
            ImGui::SameLine();
            const bool cancel = ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
            if (cancel) ImGui::CloseCurrentPopup();
            else if (entered || save) {
                if (scene.Rename(state.renameId, state.name.data())) ImGui::CloseCurrentPopup();
                else state.renameError = scene.Error();
            }
        }
        ImGui::EndPopup();
    }
    return error;
}
}
