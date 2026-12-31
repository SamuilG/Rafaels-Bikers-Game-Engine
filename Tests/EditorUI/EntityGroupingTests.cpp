#include "Runtime/Core/Application.hpp"
#include "Runtime/Renderer/RenderSystem.hpp"
#include "Runtime/Scene/blank.hpp"
#include "Runtime/Scene/EditorSceneAdapter.hpp"
#include "Runtime/UI/EditorHierarchyPanel.hpp"
#include "Runtime/Project/AssetImport.hpp"
#include "Runtime/Project/SceneDocument.hpp"
#include <imgui_internal.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace engine;
using Json = nlohmann::json;
namespace fs = std::filesystem;
void Check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
void Near(const glm::mat4& a, const glm::mat4& b) {
    for (int col = 0; col < 4; ++col) for (int row = 0; row < 4; ++row)
        Check(std::abs(a[col][row] - b[col][row]) <= 2e-4f * (1 + std::abs(a[col][row])), "world transform changed unexpectedly");
}
struct Context { SceneManager* scene = nullptr; RenderSystem* renderer = nullptr; };
class TestScene final : public GameScene {
public:
    explicit TestScene(Context& context) : context(context) {}
    void Init(RenderSystem* renderer, SceneManager* scene, PhysicsSystem* physics, InputSystem* input,
        EventSystem* events, GameplayState* state, AnimationSystem* animation, AudioSystem* audio) override {
        context.scene = scene; context.renderer = renderer;
        blankScene.Init(renderer, scene, physics, input, events, state, animation, audio);
    }
    void Update(float dt) override { blankScene.Update(dt); }
    void Shutdown() override { blankScene.Shutdown(); }
private: Context& context; blank blankScene;
};
ApplicationOptions Options(Context& context, const fs::path& output) {
    ApplicationOptions options;
    options.createScene = [&] { return std::make_unique<TestScene>(context); };
    options.editorAvailable = options.showEditorInitially = options.editingProject = options.genericScene = true;
    options.imguiIniPath = (output / "grouping-layout.ini").string();
    options.windowTitle = "Entity grouping integration (hidden)";
    return options;
}
std::vector<flecs::entity> Parts(SceneManager& scene, flecs::entity first) {
    const auto import = first.get<ModelPartSource>().instance;
    std::vector<flecs::entity> result;
    scene.get_world().each([&](flecs::entity entity, const ModelPartSource& source) { if (source.instance == import) result.push_back(entity); });
    return result;
}
void BodyMatches(SceneManager& scene, flecs::entity entity) {
    if (!entity.has<PhysicsBody>()) return;
    const auto world = scene_hierarchy::World(entity);
    auto& bodies = scene.get_physics_system()->get_body_interface();
    const auto body = JPH::BodyID(entity.get<PhysicsBody>().bodyID);
    const auto position = bodies.GetPosition(body);
    Check(glm::length(glm::vec3(position.GetX(), position.GetY(), position.GetZ()) - glm::vec3(world[3])) < 0.002f,
        "child physics body must follow the group's world position");
    const auto shape = bodies.GetShape(body);
    if (entity.has<StaticObject>() && shape->GetSubType() == JPH::EShapeSubType::Scaled) {
        const auto scale = static_cast<const JPH::ScaledShape*>(shape.GetPtr())->GetScale();
        const auto pose = DecomposePhysicsTransform(world);
        Check(pose.has_value(), "a valid grouped collider must decompose");
        Check(glm::length(pose->scale - glm::vec3(scale.GetX(), scale.GetY(), scale.GetZ())) < 0.000002f,
            "child collision shape must follow the group scale");
    }
}

void TreeWidget(EditorSceneAdapter& adapter) {
    // Reuse the actual initialized editor ImGui context, without presenting a window.
    auto frame = [&] {
        unsigned char* pixels; int width, height;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        ImGui::GetIO().DisplaySize = ImVec2(900, 700);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(ImVec2(320, 650));
        ImGui::Begin("HierarchyFixture");
        editor_hierarchy::Draw(adapter);
        ImGui::End(); ImGui::Render();
    };
    frame(); frame();
    auto* hierarchy = ImGui::FindWindowByName("HierarchyFixture");
    Check(hierarchy != nullptr, "production hierarchy UI must render");
    const auto count = adapter.EntityCount();
    ImGui::ActivateItemByID(hierarchy->GetID("New Group")); frame();
    Check(adapter.EntityCount() == count + 1 && scene_hierarchy::IsGroup(adapter.SelectedEntity()), "New Group button must create a real container");
    Check(ImGui::GetDrawData()->TotalVtxCount > 0, "hierarchy emits real ImGui draw data");
    adapter.Destroy(adapter.Selection());
    std::cout << "PASS production hierarchy widget creates a real container\n";
}

void ImportedPartNames() {
    SceneManager scene;
    scene.Init();
    auto& world = scene.get_world();
    EngineModel model;
    model.meshes.resize(1);
    model.materials.resize(1);
    // Reproduce the Edinburgh sign whose label became the Flecs path "#_437".
    model.scenes.resize(437, EngineInstance{0, glm::mat4(1), "Wall"});
    for (const char* label : {"#", "#123", "A::B", "Wall.001", "石墙", "", "Path\\Sign", ">"})
        model.scenes.push_back({0, glm::mat4(1), label});
    const auto existing = world.entity("StaticObject_442");
    const auto first = scene.load_static_model(model, 0, 0, RenderLayer::Default);
    Check(IsEntityAlive(first) && !existing.has<MeshComponent>(), "import reused an existing entity");
    Check(world.count<MeshComponent>() == model.scenes.size(), "lost mesh instances with special names");
    Check(!IsEntityAlive(world.lookup("A")), "node label created an implicit parent");
    std::vector<flecs::entity_t> parts;
    world.each([&](flecs::entity entity, const MeshComponent&) {
        const std::string name = entity.name().c_str();
        Check(!IsEntityAlive(entity.parent()) && !name.empty() && name.front() != '#' &&
            name.find("::") == std::string::npos && world.lookup(name.c_str()) == entity,
            "imported name did not round-trip as a single path segment");
        parts.push_back(entity.id());
    });
    Check(IsEntityAlive(world.lookup("Wall.001_440")) && IsEntityAlive(world.lookup("石墙_441")) &&
        IsEntityAlive(world.lookup("StaticObject_443")), "ordinary labels or the empty-name fallback changed");
    EditorSceneAdapter adapter(&scene);
    const auto group = adapter.CreateGroup(parts, "Imported");
    Check(IsEntityAlive(group) && scene_hierarchy::Subtree(group).size() == parts.size() + 1, "incomplete model group");
    const auto outer = adapter.CreateGroup({first.id(), group.id(), first.id()}, "Outer");
    Check(IsEntityAlive(outer) && group.parent() == outer && first.parent() == group, "nested selection moved a child twice");
    std::cout << "PASS literal model names, duplicate avoidance and nested group selection\n";
}

void ImportedNodeNames() {
    SceneManager scene; scene.Init();
    auto& world = scene.get_world();
    const auto existing = world.entity("_#_0");
    EngineModel model;
    model.meshes.emplace_back();
    for (const auto* name : {"#", "#42", "Block::Door", "Wall.001", "Wall.001", ""})
        model.scenes.push_back({0, glm::mat4(1), name});
    const auto first = scene.load_static_model(model, 0, 0, RenderLayer::Default);
    Check(IsEntityAlive(first) && first.name() == "_#_1" && !existing.has<MeshComponent>(),
        "a leading # must not be parsed as a Flecs ID or reuse an existing entity");
    Check(!IsEntityAlive(world.lookup("Block")) && IsEntityAlive(world.lookup("Wall.001_4")),
        "node labels must not introduce scopes or change ordinary mesh names");
    const auto layer = RenderLayer::Default;
    scene.load_dynamic_model(model, -1, 0, 0, layer);
    scene.load_compound_model(model, 1, 0, 0, layer);
    scene.load_C_model(model, 1, 0, 0, layer);
    scene.load_animated_model(model, 0, 0);
    std::vector<flecs::entity_t> ids;
    world.each([&](flecs::entity entity, const MeshComponent&) {
        Check(!IsEntityAlive(entity.parent()) && scene.find_entity(entity.name().c_str()) == entity,
            "each imported part must be individually addressable at the scene root");
        if (entity.has<StaticObject>()) ids.push_back(entity.id());
    });
    Check(world.count<MeshComponent>() == 5 * model.scenes.size() && model.scenes.front().name == "#",
        "imports must keep distinct parts and preserve the original source labels");
    EditorSceneAdapter adapter(&scene);
    const auto group = adapter.CreateGroup(ids, "Buildings");
    Check(IsEntityAlive(group) && first.parent() == group, "sanitized names must survive grouping");
    const auto outer = adapter.CreateGroup({first.id(), group.id(), group.id()}, "City");
    Check(IsEntityAlive(outer) && group.parent() == outer && first.parent() == group,
        "a nested or repeated selection must only move the selected roots");
    std::cout << "PASS imported node names, collisions and grouped hierarchy\n";
}

void SelectionAndRenameRules() {
    SceneManager fixture; fixture.Init();
    EditorSceneAdapter adapter(&fixture);
    const auto a = adapter.CreateGroup({}, "A"), b = adapter.CreateGroup({}, "B");
    const auto c = adapter.CreateGroup({}, "C"), d = adapter.CreateGroup({}, "D");
    const auto hidden = adapter.CreateGroup({}, "Hidden");
    Check(adapter.Reparent({hidden.id()}, a.id()), "selection fixture needs a collapsed child");
    const std::vector<flecs::entity_t> rows{a.id(), b.id(), c.id(), d.id()};
    adapter.Select(b.id()); adapter.SelectRange(d.id(), rows);
    Check(adapter.SelectedIds().size() == 3 && adapter.IsSelected(b.id()) && adapter.IsSelected(c.id()) && adapter.Selection() == d.id(), "forward range selection failed");
    adapter.SelectRange(a.id(), rows);
    Check(adapter.SelectedIds().size() == 2 && adapter.IsSelected(a.id()) && adapter.IsSelected(b.id()) && !adapter.IsSelected(c.id()), "reverse Shift range must retain the original anchor");
    adapter.SelectRange(c.id(), rows);
    Check(adapter.SelectedIds().size() == 2 && adapter.IsSelected(b.id()) && adapter.IsSelected(c.id()), "repeated Shift must shrink from the original anchor");
    adapter.Select(a.id()); adapter.Select(d.id(), true); adapter.SelectRange(c.id(), rows, true);
    Check(adapter.SelectedIds().size() == 3 && adapter.IsSelected(a.id()) && adapter.IsSelected(c.id()) && adapter.IsSelected(d.id()) && !adapter.IsSelected(b.id()), "Ctrl+Shift must add a range without clearing other selection");
    adapter.Select(hidden.id()); adapter.SelectRange(c.id(), rows);
    Check(adapter.SelectedIds().size() == 1 && adapter.IsSelected(c.id()) && !adapter.IsSelected(hidden.id()), "collapsed anchor must fall back to the clicked row");
    adapter.Select(b.id()); fixture.DestroyEntity(b); adapter.SelectRange(d.id(), rows);
    Check(adapter.SelectedIds().size() == 1 && adapter.IsSelected(d.id()), "deleted range anchor must not leave stale selection");
    const auto identity = a.get<SceneEntityIdentity>().value;
    const auto transform = scene_hierarchy::World(hidden);
    Check(adapter.Rename(a.id(), "  Environment  ") && std::string(a.name().c_str()) == "Environment", "rename must trim surrounding whitespace");
    Check(!adapter.Rename(a.id(), "   ") && !adapter.Rename(a.id(), "Invalid::Name"), "invalid group names must be rejected");
    Check(adapter.Rename(a.id(), "C") && std::string(a.name().c_str()) == "C_1", "duplicate sibling names must receive a unique suffix");
    Check(a.get<SceneEntityIdentity>().value == identity && hidden.parent() == a, "rename must preserve identity and children");
    Near(scene_hierarchy::World(hidden), transform);
    std::cout << "PASS range anchors, reverse/additive ranges, collapsed/deleted rows and safe group rename\n";
}

void HierarchyCacheInvalidation() {
    SceneManager fixture; fixture.Init();
    EditorSceneAdapter adapter(&fixture);
    const auto root = adapter.CreateGroup({}, "Root");
    const auto index = adapter.Hierarchy();
    Check(index->count == 1, "initial hierarchy index");
    auto child = fixture.get_world().entity().child_of(root).set<LocalTransform>({glm::mat4(1)});
    Check(adapter.EntityCount() == 2 && index->children.at(root.id()).front() == child.id(),
        "external add must update the hierarchy and count together");
    const auto revision = index->revision;
    child.set<LocalTransform>({glm::mat4(2)});
    adapter.SetVisible(root.id(), false);
    Check(adapter.Hierarchy()->revision == revision && !adapter.Inspect(root.id()).visible,
        "transform/visibility changes must stay live without rebuilding the index");
    child.remove(flecs::ChildOf, flecs::Wildcard);
    Check(adapter.Hierarchy()->children.at(0).size() == 2, "external unparent with unchanged count");
    child.child_of(root);
    Check(adapter.Hierarchy()->children.at(root.id()).front() == child.id(), "external reparent");
    child.set_name("Preview_Object");
    Check(adapter.EntityCount() == 1, "preview renamed outside the adapter must be filtered");
    child.set_name("Child");
    Check(adapter.EntityCount() == 2, "renaming a preview must restore its row");
    child.disable();
    Check(adapter.EntityCount() == adapter.ListEntities().size(), "disabled entity membership mismatch");
    child.enable();
    Check(adapter.EntityCount() == 2, "re-enable must restore membership");
    editor_hierarchy::InteractionState state;
    state.UpdateGrouping(adapter, true);
    Check(state.canGroup, "group selection should be eligible initially");
    const auto beforeBinding = adapter.Hierarchy()->revision;
    child.add<RiderBinding>();
    state.UpdateGrouping(adapter, adapter.Hierarchy()->revision != beforeBinding);
    Check(!state.canGroup, "new vehicle attachment must invalidate cached group eligibility");
    child.destruct();
    const auto replacement = fixture.get_world().entity().set<LocalTransform>({glm::mat4(1)});
    Check(adapter.EntityCount() == 2 && !index->children.contains(root.id()) &&
        index->children.at(0).size() == 2 && adapter.IsAlive(replacement.id()),
        "equal-count replacement must discard the previous generation");
    fixture.Shutdown(); fixture.Init();
    Check(adapter.EntityCount() == 0 && adapter.Hierarchy() != index,
        "reinitializing the same SceneManager must use the new world's cache");
    std::cout << "PASS hierarchy invalidation, membership, selection restrictions and world reset\n";
}

void RealHierarchyInteractions() {
    SceneManager fixture; fixture.Init();
    EditorSceneAdapter adapter(&fixture);
    const auto a = adapter.CreateGroup({}, "A"), b = adapter.CreateGroup({}, "B");
    const auto c = adapter.CreateGroup({}, "C"), d = adapter.CreateGroup({}, "D");
    const auto hidden = adapter.CreateGroup({}, "Hidden");
    Check(adapter.Reparent({hidden.id()}, a.id()), "UI fixture needs a collapsed child");
    adapter.Select(d.id());
    auto& io = ImGui::GetIO();
    const auto frame = [&] {
        unsigned char* pixels; int width, height; io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        io.DisplaySize = ImVec2(900, 700); io.DeltaTime = 1.0f / 60;
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(ImVec2(380, 650));
        ImGui::Begin("InteractionFixture"); editor_hierarchy::Draw(adapter); ImGui::End(); ImGui::Render();
    };
    frame(); frame();
    ImGuiWindow* list = nullptr;
    for (auto* window : GImGui->Windows)
        if (window->ParentWindow && std::string(window->ParentWindow->Name) == "InteractionFixture" && std::strstr(window->Name, "EntityList")) list = window;
    Check(list != nullptr, "real hierarchy list must exist");
    const auto click = [&](int row, bool shift = false, bool ctrl = false, int button = 0) {
        io.AddKeyEvent(ImGuiMod_Shift, shift); io.AddKeyEvent(ImGuiMod_Ctrl, ctrl);
        io.AddMousePosEvent(list->DC.CursorStartPos.x + 90, list->DC.CursorStartPos.y + row * ImGui::GetTextLineHeightWithSpacing() + ImGui::GetTextLineHeight() * 0.5f);
        frame(); io.AddMouseButtonEvent(button, true); frame(); io.AddMouseButtonEvent(button, false); frame();
        io.AddKeyEvent(ImGuiMod_Shift, false); io.AddKeyEvent(ImGuiMod_Ctrl, false); frame();
    };
    click(1);
    Check(adapter.Selection() == b.id(), "real row click must select B");
    click(3, true);
    Check(adapter.SelectedIds().size() == 3 && adapter.IsSelected(b.id()) && adapter.IsSelected(c.id()) && adapter.IsSelected(d.id()), "real Shift+left-click must select the visible B-D range");
    Check(!adapter.IsSelected(hidden.id()), "collapsed children must not be selected by a visible range");
    click(0, true);
    Check(adapter.SelectedIds().size() == 2 && adapter.IsSelected(a.id()) && adapter.IsSelected(b.id()), "real reverse Shift click must retain anchor B");
    click(3, false, true); click(2, true, true);
    Check(adapter.SelectedIds().size() == 4, "real Ctrl+Shift click must append a range");
    click(2);
    Check(adapter.SelectedIds().size() == 1 && adapter.Selection() == c.id(), "a plain click must collapse the previous range on release");
    const auto press = [&](ImGuiKey key) { io.AddKeyEvent(key, true); frame(); io.AddKeyEvent(key, false); frame(); frame(); };
    const auto popup = [&] { return ImGui::FindWindowByName(editor_hierarchy::kRenamePopup); };
    press(ImGuiKey_F2);
    if (!popup() || !popup()->Active || !io.WantTextInput)
        std::cerr << "Rename focus: popup=" << (popup() != nullptr) << " active=" << (popup() && popup()->Active)
            << " text=" << io.WantTextInput << " nav=" << (GImGui->NavWindow ? GImGui->NavWindow->Name : "none") << '\n';
    Check(popup() && popup()->Active && io.WantTextInput, "F2 must open and focus the actual rename dialog");
    io.AddInputCharactersUTF8("RenamedGroup"); frame(); press(ImGuiKey_Enter);
    Check(std::string(c.name().c_str()) == "RenamedGroup", "Enter must commit the actual group name");
    press(ImGuiKey_F2);
    io.AddInputCharactersUTF8("Cancelled"); frame(); press(ImGuiKey_Escape);
    Check(std::string(c.name().c_str()) == "RenamedGroup", "Escape must cancel the rename without mutation");
    click(2, false, false, 1);
    ImGuiWindow* context = nullptr;
    for (auto* window : GImGui->Windows)
        if (window->Active && (window->Flags & ImGuiWindowFlags_Popup) && !(window->Flags & ImGuiWindowFlags_Modal)) context = window;
    Check(context != nullptr, "right-click must expose the hierarchy context menu");
    ImGui::ActivateItemByID(context->GetID("Rename Group")); frame(); frame();
    Check(popup() && popup()->Active, "context menu must open the same group rename dialog");
    press(ImGuiKey_Escape);
    std::cout << "PASS real ImGui Shift/Ctrl+Shift clicks, F2, Enter/Escape and context-menu rename\n";
    for (int i = 0; i < 256; ++i)
        fixture.get_world().entity().child_of(a).set<LocalTransform>({glm::mat4(1)});
    const auto children = adapter.Hierarchy()->children.at(a.id());
    adapter.Select(children.front());
    frame(); frame();
    Check(list->ScrollMax.y > list->Size.y, "selecting a hidden child must reveal its expanded branch");
    ImGui::SetScrollY(list, list->ScrollMax.y);
    frame(); frame();
    click(static_cast<int>(children.size()), true);
    Check(adapter.SelectedIds() == children, "Shift selection must cross clipped rows in hierarchy order");
    std::cout << "PASS expanded hierarchy scroll and Shift selection across clipped rows\n";
}

void PickWithoutBodies(Context& ctx, const std::string& modelPath) {
    auto& scene = *ctx.scene;
    scene.LoadDocumentModel(ctx.renderer, modelPath.c_str(), ModelPhysicsType::Static, -1.f, glm::mat4(1));
    Check(scene.get_world().count<PhysicsBody>() == 0, "document fixture must start without bodies");
    EditorSceneAdapter adapter(&scene);
    auto part = flecs::entity::null();
    scene.get_world().each([&](flecs::entity e, const ModelPartSource&) { part = e; });
    Check(IsEntityAlive(part), "fixture has no renderable parts");
    const auto root = adapter.GroupImportedModel(part.id());
    const auto& mesh = scene.get_model().meshes.at(part.get<MeshComponent>().meshIndex);
    const auto world = scene_hierarchy::World(part);
    const auto point = [&](size_t i) { return glm::vec3(world * glm::vec4(mesh.positions[mesh.indices[i]], 1.f)); };
    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const auto a = point(i), b = point(i+1), c = point(i+2);
        const auto normal = glm::cross(b - a, c - a);
        if (glm::length(normal) < 1e-7f) continue;
        const auto center = (a+b+c) / 3.f;
        const auto dir = glm::normalize(normal);
        const auto up = std::abs(dir.y) < .9f ? glm::vec3(0,1,0) : glm::vec3(0,0,1);
        const auto camera = glm::inverse(glm::lookAt(center + dir, center, up));
        const auto projection = glm::perspectiveRH_ZO(glm::radians(60.f), 1.f, .01f, 100.f);
        auto click = [&] { return adapter.Pick(100, 100, 200, 200, camera, projection); };
        const auto hit = click();
        Check(IsEntityAlive(hit) && hit.has<MeshComponent>() && hit.parent() == root, "mesh without a physics body must be selectable");
        root.add<scene_hierarchy::PickAsGroup>();
        Check(click() == root, "a viewport click should resolve the assembly");
        Check(adapter.SetVisible(root.id(), false) && !IsEntityAlive(click()), "hidden assembly intercepted a click");
        Check(adapter.SetVisible(root.id(), true) && click() == root, "unhidden assembly must be selectable again");
        std::cout << "PASS no-body viewport picking, group and inherited visibility\n";
        return;
    }
    throw std::runtime_error("Picking fixture needs a non-degenerate triangle");
}

Json ExerciseGroups(Context& ctx, const std::string& importedModel) {
    auto& scene = *ctx.scene; auto& renderer = *ctx.renderer;
    EditorSceneAdapter adapter(&scene);
    const auto initial = glm::translate(glm::mat4(1), {3, 2, -4}) * glm::scale(glm::mat4(1), glm::vec3(0.028f));
    const auto first = scene.LoadModel(&renderer, "Assets/Models/sponza.glb", ModelPhysicsType::Static, 0, initial);
    Check(IsEntityAlive(first), "Sponza import failed");
    const auto parts = Parts(scene, first);
    Check(parts.size() > 1, "Sponza must contain multiple mesh entities");
    for (auto part : parts) Check(part.has<PhysicsBody>(), "every Sponza part needs its real collision body");
    std::unordered_map<flecs::entity_t, glm::mat4> before;
    for (auto part : parts) before[part.id()] = scene_hierarchy::World(part);
    const auto root = adapter.GroupImportedModel(first.id(), &initial);
    Check(IsEntityAlive(root) && std::string(root.name().c_str()) == "sponza", "the imported model needs a named root");
    Near(root.get<LocalTransform>().matrix, initial);
    for (auto part : parts) {
        Check(part.parent() == root, "every imported mesh must be under its model root");
        Near(scene_hierarchy::World(part), before.at(part.id())); BodyMatches(scene, part);
    }
    Check(adapter.GroupImportedModel(parts.front().id()) == root, "grouping an already grouped import should select its existing root");
    auto moved = glm::translate(glm::mat4(1), {1, 3, 2}) * glm::rotate(glm::mat4(1), 0.4f, glm::vec3(0, 1, 0)) *
        glm::scale(glm::mat4(1), glm::vec3(2)) * initial;
    Check(adapter.SetTransform(root.id(), moved), "group transform edit failed");
    for (auto part : parts) { Near(scene_hierarchy::World(part), moved * glm::inverse(initial) * before.at(part.id())); BodyMatches(scene, part); }
    const auto countVisible = scene.get_render_batches().size();
    Check(countVisible >= parts.size(), "grouped meshes still render");
    adapter.SetVisible(root.id(), false);
    Check(scene.get_render_batches().size() == countVisible - parts.size(), "parent visibility must hide all children");
    adapter.SetVisible(root.id(), true);
    Check(scene.get_render_batches().size() == countVisible, "showing group must restore child rendering");
    std::cout << "PASS real Sponza import: one root, preserved poses, group TRS, Jolt bodies and inherited visibility\n";

    const auto branch = adapter.CreateGroup({}, "Other");
    Check(adapter.SetTransform(branch.id(), glm::translate(glm::mat4(1), {-8, 1, 5}) *
        glm::rotate(glm::mat4(1), 0.3f, glm::vec3(0, 1, 0))), "branch transform failed");
    const auto child = parts.front(); const auto originalWorld = scene_hierarchy::World(child);
    Check(adapter.Reparent({child.id()}, branch.id()), "moving existing mesh into another group failed");
    Near(scene_hierarchy::World(child), originalWorld); BodyMatches(scene, child);
    auto childWorld = glm::translate(glm::mat4(1), {2, 0, 0}) * originalWorld;
    Check(adapter.SetWorldTransform(child.id(), childWorld), "world-space gizmo failed under a rotated parent");
    Near(scene_hierarchy::World(child), childWorld); BodyMatches(scene, child);
    const auto oldLocal = branch.get<LocalTransform>().matrix;
    Check(!adapter.Reparent({branch.id()}, child.id()), "parent cycle must be rejected"); Near(branch.get<LocalTransform>().matrix, oldLocal);
    const auto camera = FindGameCameraEntity(scene.get_world());
    const auto unchangedCount = adapter.EntityCount();
    Check(!IsEntityAlive(adapter.CreateGroup({camera.id(), child.id()})), "reserved game camera must stay at root");
    Check(adapter.EntityCount() == unchangedCount && !IsEntityAlive(camera.parent()), "rejected grouping must leave the world untouched");
    auto singular = glm::mat4(1); singular[0][0] = 0;
    Check(!adapter.SetTransform(branch.id(), singular), "singular group transform must be rejected");
    Near(scene_hierarchy::World(child), childWorld);
    Check(adapter.Ungroup(branch.id()), "ungroup failed"); Near(scene_hierarchy::World(child), childWorld); BodyMatches(scene, child);
    Check(!IsEntityAlive(child.parent()), "ungroup must restore children to the original parent");
    adapter.Select(child.id()); adapter.Select(parts[1].id(), true);
    Check(adapter.SelectedIds().size() == 2, "multi-selection must retain both entities");
    const auto mixed = adapter.CreateGroup(adapter.SelectedIds(), "Selection");
    Check(IsEntityAlive(mixed) && child.parent() == mixed && parts[1].parent() == mixed, "manual multi-entity grouping failed");
    Near(scene_hierarchy::World(child), childWorld);
    const auto nested = adapter.CreateGroup({root.id(), mixed.id()}, "Environment");
    Check(IsEntityAlive(nested) && root.parent() == nested && mixed.parent() == nested, "nested grouping failed");
    Check(scene_hierarchy::PickTarget(child) == child, "ordinary groups must preserve direct part selection");
    nested.add<scene_hierarchy::PickAsGroup>();
    Check(scene_hierarchy::PickTarget(child) == nested, "viewport must find a tagged ancestor");
    mixed.add<scene_hierarchy::PickAsGroup>();
    Check(scene_hierarchy::PickTarget(child) == mixed, "the closest tagged assembly must win");
    adapter.Select(child.id());
    Check(adapter.SelectedEntity() == child, "explicit hierarchy selection must still reach individual materials");
    Check(adapter.Rename(mixed.id(), "SelectedParts"), "group rename failed");
    glm::vec3 minimum, maximum;
    Check(adapter.WorldBounds(nested.id(), minimum, maximum) && glm::length(maximum - minimum) > 1, "group framing needs combined child bounds");
    const auto dynamic = scene.LoadModel(&renderer, importedModel.c_str(), ModelPhysicsType::Dynamic, 1,
        glm::translate(glm::mat4(1), {2, 5, 0}) * glm::scale(glm::mat4(1), glm::vec3(0.5f)));
    Check(IsEntityAlive(dynamic) && dynamic.has<MeshComponent>() && dynamic.has<PhysicsBody>(),
        "A real GLB imported from outside Assets should load as a renderable entity with physics");
    const auto dynamicGroup = adapter.CreateGroup({dynamic.id()}, "DynamicGroup");
    Check(adapter.SetTransform(dynamicGroup.id(), dynamicGroup.get<LocalTransform>().matrix * glm::scale(glm::mat4(1), glm::vec3(2))), "dynamic group scaling failed");
    const auto dynamicShape = scene.get_physics_system()->get_body_interface().GetShape(JPH::BodyID(dynamic.get<PhysicsBody>().bodyID));
    Check(dynamicShape->GetSubType() == JPH::EShapeSubType::Scaled, "dynamic group needs a scaled collision wrapper");
    const auto dynamicScale = static_cast<const JPH::ScaledShape*>(dynamicShape.GetPtr())->GetScale();
    Check(std::abs(dynamicScale.GetX() - 2) < 1e-4f, "dynamic collider must scale relative to its baked import scale");
    Check(adapter.Reparent({dynamicGroup.id()}, nested.id()), "dynamic group nesting failed");
    TreeWidget(adapter);
    std::cout << "PASS multi-selection, nested groups, world gizmos, reparent/ungroup, cycles and camera protection\n";
    return CaptureSceneDocument(scene, renderer);
}

void CompareDocuments(const Json& a, const Json& b) {
    if (a.is_number() && b.is_number()) {
        Check(std::abs(a.get<double>() - b.get<double>()) < 1e-3 * (1 + std::abs(a.get<double>())), "scene document number changed after reload"); return;
    }
    Check(a.type() == b.type() && a.size() == b.size(), "scene document structure changed after reload");
    if (a.is_object()) for (auto it = a.begin(); it != a.end(); ++it) CompareDocuments(it.value(), b.at(it.key()));
    else if (a.is_array()) for (std::size_t i = 0; i < a.size(); ++i) CompareDocuments(a[i], b[i]);
    else Check(a == b, "scene document value changed after reload");
}
int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    try {
        Check(argc == 2, "Expected test output directory");
        const auto output = fs::absolute(argv[1]); fs::create_directories(output);
        const auto sceneFile = output / "grouped.scene.json";
        struct ImportFixture {
            fs::path outsideCopy, destination, importedCopy;
            ~ImportFixture() {
                std::error_code ignored;
                if (!outsideCopy.empty()) fs::remove(outsideCopy, ignored);
                if (!importedCopy.empty()) fs::remove(importedCopy, ignored);
                if (!destination.empty()) fs::remove(destination, ignored);
            }
        } asset;
        const auto fixtureId = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        const auto root = fs::canonical("Assets");
        const auto folder = root / ("EditorAssetImportTest-" + fixtureId);
        Check(fs::create_directory(folder), "Could not create isolated asset import test folder");
        asset.destination = folder;
        const auto outsideCopy = output / fs::u8path("信标-" + fixtureId + ".glb");
        Check(fs::copy_file(root / "Models/Beacon.glb", outsideCopy), "Could not create project-external GLB fixture");
        asset.outsideCopy = outsideCopy;
        asset.importedCopy = asset_import::ImportFile(asset.outsideCopy, root, asset.destination);
        const auto modelPath = ProjectPathText(fs::path("Assets") / asset.importedCopy.lexically_relative(root));
        Check(fs::remove(asset.outsideCopy), "Could not remove external copy before loading the imported asset");
        asset.outsideCopy.clear();
        Json document;
        ImportedPartNames();
        HierarchyCacheInvalidation();
        ImportedNodeNames();
        { Context ctx; Application app(Options(ctx, output)); SelectionAndRenameRules(); RealHierarchyInteractions();
          document = ExerciseGroups(ctx, modelPath);
          Check(std::any_of(document["models"].begin(), document["models"].end(), [&](const auto& model) { return model["asset"] == modelPath; }),
              "Saved scene must reference the project's copy of the imported GLB");
          std::ofstream(sceneFile) << document.dump(2); }
        { Context ctx; auto options = Options(ctx, output); options.sceneSnapshotPath = sceneFile.string(); Application app(std::move(options));
          CompareDocuments(document, CaptureSceneDocument(*ctx.scene, *ctx.renderer));
          EditorSceneAdapter adapter(ctx.scene);
          const auto group = ctx.scene->get_world().lookup("Environment");
          Check(IsEntityAlive(group), "saved group root was not restored");
          const auto restored = group.lookup("SelectedParts");
          Check(group.has<scene_hierarchy::PickAsGroup>() && IsEntityAlive(restored) && restored.has<scene_hierarchy::PickAsGroup>(),
              "saved viewport selection targets were not restored");
          std::vector<uint32_t> bodies;
          const auto subtree = scene_hierarchy::Subtree(group);
          for (auto node : subtree) if (node.has<PhysicsBody>()) { BodyMatches(*ctx.scene, node); bodies.push_back(node.get<PhysicsBody>().bodyID); }
          Check(!bodies.empty() && adapter.Destroy(group.id()), "deleting a restored group failed");
          for (auto node : subtree) Check(!IsEntityAlive(node), "deleting a group must delete every child");
          Check(ctx.scene->get_world().count<PhysicsBody>() == 0, "group deletion must release every child body");
          PickWithoutBodies(ctx, modelPath); }
        std::cout << "PASS saved hierarchy round trip, restored physics and recursive group deletion\n"
            << "PASS real external GLB import with a Unicode filename, renderable entity and closed/reopened scene\n"
            << "All entity grouping integration tests passed.\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
}
