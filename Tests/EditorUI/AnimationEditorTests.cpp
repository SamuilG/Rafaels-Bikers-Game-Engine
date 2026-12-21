#include "Runtime/UI/AnimationEditor.hpp"
#include "Runtime/Project/AnimatorSerialization.hpp"
#include <imgui_internal.h>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>

namespace {
using namespace engine;
using namespace engine::animation_editor;
struct Item { ImRect bounds; std::string label; ImGuiItemFlags flags{}; };
std::unordered_map<ImGuiID, Item> items;

void Require(bool condition, const std::string& message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message.c_str());
        std::exit(1);
    }
}

Item Find(const char* label) {
    for (const auto& [id, item] : items) if (item.label == label) return item;
    Require(false, std::string("No widget named ") + label);
    return {};
}

std::shared_ptr<SkeletonInstance> Character() {
    EngineModel model;
    const auto offset = glm::translate(glm::mat4(1), glm::vec3(0, .25f, 0));
    model.nodes = {{-1, glm::mat4(1), "Hip"}, {0, offset, "Knee"}, {1, offset, "Foot"}};
    model.skins.push_back({{0, 1, 2}});
    EngineAnimation clip;
    clip.name = "Step";
    clip.duration = 2.f;
    clip.channels = {{0, 0, 0}};
    clip.samplers.push_back({{0, 2}, {{0,0,0,0}, {1,0,0,0}}});
    model.animations.push_back(clip);
    clip.name = "Run";
    clip.duration = 1.f;
    clip.samplers[0].times[1] = 1.f;
    model.animations.push_back(clip);
    return std::make_shared<SkeletonInstance>(std::make_shared<SkeletonAsset>(model));
}

struct Fixture {
    flecs::world world;
    flecs::entity group = world.entity("Walker").set<LocalTransform>({glm::mat4(1)});
    std::shared_ptr<SkeletonInstance> rig = Character();
    flecs::entity part = world.entity("Clothes").child_of(group).set<SkinComponent>({0, {}, rig});
    flecs::entity owner = world.entity("Body").child_of(group).set<SkinComponent>({0, {}, rig}).set<AnimatorComponent>({rig});
    animation_editor::Window editor;
    bool runtime = false, paused = false;
    int overlayVertices = 0;

    Fixture() {
        auto* context = ImGui::CreateContext();
        context->TestEngineHookItems = true;
        auto& io = ImGui::GetIO();
        io.IniFilename = io.LogFilename = nullptr;
        io.DisplaySize = {1280, 1024};
        unsigned char* pixels;
        int width, height;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        editor.open = true;
        Frame(); Frame();
    }
    ~Fixture() { ImGui::DestroyContext(); }

    void Frame() {
        items.clear();
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({10, 10}, ImGuiCond_Always);
        if (auto* panel = ImGui::FindWindowByName("Animation Editor###AnimationEditor"))
            ImGui::SetWindowSize(panel, {850, 975});
        editor.Draw(group, runtime, paused);
        ImGui::SetNextWindowPos({890, 10});
        ImGui::SetNextWindowSize({365, 420});
        ImGui::Begin("Viewport");
        const auto before = ImGui::GetWindowDrawList()->VtxBuffer.Size;
        editor.Overlay(group, glm::mat4(1.f), ImGui::GetCursorScreenPos(), ImGui::GetContentRegionAvail());
        overlayVertices = ImGui::GetWindowDrawList()->VtxBuffer.Size - before;
        ImGui::End();
        ImGui::Render();
    }
    void Click(const char* label, float ratio = .5f) {
        const auto bb = Find(label).bounds;
        auto& io = ImGui::GetIO();
        io.AddMousePosEvent(bb.Min.x + bb.GetWidth() * ratio, bb.GetCenter().y);
        Frame(); Frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        Frame();
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        Frame(); Frame();
    }
};

void PlaybackChecks() {
    Fixture f;
    auto& rig = *f.rig;
    Require(Resolve(f.group).part == f.owner && Resolve(f.part).rig == f.rig, "group and mesh resolve to the same player");
    const auto baseline = SerializeSceneAnimation(rig.animator, rig.chains, rig.constraints);
    f.Click("Preview");
    Require(rig.previewPlaying && rig.preview && rig.preview->playing, "preview button starts a copy");
    EvaluateAnimator(*rig.preview, rig.asset->clips, rig.asset->rest, .25f, rig.pose);
    Require(rig.preview->currentTime == .25f && rig.animator.currentTime == 0, "independent preview clock");
    f.Click("Pause");
    Require(!rig.previewPlaying && !rig.preview->playing, "preview pauses");
    f.Click("##scrub", .75f);
    Require(std::abs(rig.preview->currentTime - 1.5f) < .01f, "scrub maps 75 percent to 1.5 seconds");
    AnimationSystem::EvaluatePreview(rig, glm::mat4(1));
    Require(std::abs(rig.globals[0][3].x - .75f) < .01f, "pose sampled at cursor");
    f.Click("Loop");
    Require(!rig.preview->looping && baseline == SerializeSceneAnimation(rig.animator, rig.chains, rig.constraints),
        "preview edits do not change saved startup settings");
    f.Click("Events");
    f.Click("Add event at cursor");
    Require(rig.animator.events.size() == 1 && std::abs(rig.animator.events[0].time - 1.5f) < .01f, "authored event follows cursor");
    f.Click("Stop Preview");
    Require(!rig.preview && rig.animator.looping, "stop restores authored controller");
    f.Click("##scrub", .2f);
    Require(rig.preview && !rig.previewPlaying && !rig.preview->playing, "scrubbing from rest creates a paused preview");
    f.editor.open = false;
    f.Frame();
    Require(!rig.preview, "closing the editor discards preview");
    f.editor.open = true;
    f.runtime = f.paused = true;
    f.Frame(); f.Frame();
    f.Click("##scrub", .85f);
    Require(!rig.preview && rig.animator.currentTime == 0.f, "paused Play prevents changes");
    f.paused = false;
    f.Frame();
    f.Click("##scrub", .25f);
    Require(!rig.preview && !rig.animator.playing && std::abs(rig.animator.currentTime - .5f) < .01f, "runtime scrubbing controls live player");
    auto other = f.world.entity().child_of(f.group).set<SkinComponent>({0, {}, Character()});
    Require(!Resolve(f.group).rig && Resolve(other).rig != f.rig, "ambiguous groups require mesh selection");
    std::puts("PASS group, preview, scrubbing, event markers, edit/Play isolation");
}

void RootMotionChecks() {
    Fixture f;
    auto& rig = *f.rig;
    auto& a = rig.animator;
    f.Click("Root motion");
    Require(!a.extractRootRotation && (Find("Extract rotation").flags & ImGuiItemFlags_Disabled),
        "rotation extraction requires a root node");
    f.Click("Root node");
    f.Click("[0] Hip");
    Require(a.rootMotionNode == 0 && !a.extractRootRotation, "translation-only is the default");
    f.Click("Preview");
    f.Click("Extract rotation");
    Require(a.extractRootRotation && !rig.preview, "rotation extraction invalidates stale preview");
    f.Click("Root node");
    f.Click("None");
    Require(a.rootMotionNode == -1 && !a.extractRootRotation && (Find("Extract rotation").flags & ImGuiItemFlags_Disabled),
        "clearing the root disables both translation and rotation extraction");
    std::puts("PASS optional root rotation, preview invalidation and clearing the root node");
}

void GraphAndRigChecks() {
    Fixture f;
    auto& rig = *f.rig;
    auto& a = rig.animator;
    Require((Find("Add chain ending here").flags & ImGuiItemFlags_Disabled) != 0, "no IK tip without two parents");
    f.editor.node = 2;
    f.Frame();
    f.Click("Add chain ending here");
    Require(rig.chains.size() == 1 && rig.chains[0].root == 0 && rig.chains[0].mid == 1 && rig.chains[0].end == 2 &&
            rig.chains[0].target == glm::vec3(0, .5f, 0), "chain initializes to the current pose");
    Require(f.overlayVertices > 0, "skeleton overlay generated viewport geometry");
    f.Click("Limit selected node");
    Require(rig.constraints.size() == 1 && rig.constraints[0].node == 2, "selected node limit");
    f.Click("State machine");
    f.editor.newParameter = "Speed";
    f.Frame(); f.Click("Add parameter");
    for (auto state : {"Idle", "Run"}) {
        f.editor.newState = state;
        f.Frame(); f.Click("Add state");
    }
    f.Click("Add transition");
    Require(a.parameters.contains("Speed") && a.states.size() == 2 && a.transitions.size() == 1 &&
            a.transitions.front().from == "Idle" && a.transitions.front().to == "Run", "parameter, states and transition");
    f.Click("Idle   [0] Step###stateSettings", .01f);
    f.Click("Create 1D blend tree");
    Require(a.states.front().blendTree.size() == 2 && a.states.front().blendParameter == "Speed", "blend tree uses parameter");
    a.SetParameter("Speed", .8f);
    Require(a.PlayState(rig.asset->clips, "Idle"), "start blend tree");
    f.Click("##scrub", .75f);
    f.Click("Events");
    f.Click("Add event at cursor");
    Require(std::abs(rig.preview->currentTime - 1.5f) < .01f && a.events.size() == 1 &&
        a.events[0].animIndex == 1 && std::abs(a.events[0].time - .75f) < .01f,
        "events use dominant clip time even when the blend clock has a different duration");
    rig.chains.push_back({});
    rig.chains.back().enabled = false;
    rig.constraints.push_back({});
    rig.constraints.back().enabled = false;
    const auto saved = SerializeSceneAnimation(a, rig.chains, rig.constraints);
    const auto restored = DeserializeSceneAnimation(saved);
    ValidateSceneAnimationBindings(restored.animator, restored.chains, restored.constraints, rig.asset->nodes, rig.asset->clips);
    for (const auto* field : {"chains", "constraints"}) {
        auto invalid = saved;
        invalid[field][1]["enabled"] = true;
        bool rejected = false;
        try { DeserializeSceneAnimation(invalid); } catch (const std::exception&) { rejected = true; }
        Require(rejected, "missing nodes allowed only when explicitly disabled");
    }
    Translator::SetLanguage(Language::Chinese);
    f.Frame(); f.Frame();
    f.Click(_SL("Skeleton"));
    Require(!rig.showSkeleton && f.overlayVertices == 0, "translated skeleton toggle hides overlay");
    std::puts("PASS IK, limits, blend tree, states, serialization of disabled drafts, language switch");
}
} // namespace

void ImGuiTestEngineHook_ItemAdd(ImGuiContext* context, ImGuiID id, const ImRect& bounds, const ImGuiLastItemData* data) {
    if (!id) return;
    // BeginCombo submits bounds without a label hook.
    const auto* window = context->CurrentWindow;
    if (window && !window->IDStack.empty() && id == ImHashStr("Root node", 0, window->IDStack.back()))
        items[id].label = "Root node";
    items[id].bounds = data ? data->NavRect : bounds;
    items[id].flags = data ? data->ItemFlags : 0;
}
void ImGuiTestEngineHook_ItemInfo(ImGuiContext*, ImGuiID id, const char* label, ImGuiItemStatusFlags) {
    if (id) items[id].label = label ? label : "";
}
void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}
const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID id) {
    const auto item = items.find(id);
    return item == items.end() ? nullptr : item->second.label.c_str();
}

int main() {
    PlaybackChecks();
    RootMotionChecks();
    GraphAndRigChecks();
}
