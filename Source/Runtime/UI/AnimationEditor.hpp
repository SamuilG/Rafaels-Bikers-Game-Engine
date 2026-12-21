#pragma once
#include "AnimationGraphEditor.hpp"
#include "SkeletonInspector.hpp"
#include "../Scene/SceneHierarchy.hpp"
#include <memory>

namespace engine::animation_editor {

struct Selection {
    std::shared_ptr<SkeletonInstance> rig;
    flecs::entity part = flecs::entity::null();
};

// The browser selects the new model group, whereas the hierarchy can select
// an individual mesh. Do not silently edit one actor in a multi-actor group.
inline Selection Resolve(flecs::entity selected) {
    if (!IsEntityAlive(selected)) return {};
    if (selected.has<SkinComponent>()) return {selected.get<SkinComponent>().instance, selected};
    if (!scene_hierarchy::IsGroup(selected)) return {};
    Selection result;
    bool ambiguous = false;
    selected.children([&](flecs::entity child) {
        if (!child.has<SkinComponent>()) return;
        const auto& rig = child.get<SkinComponent>().instance;
        if (!rig) return;
        if (result.rig && result.rig != rig) ambiguous = true;
        if (!result.rig || child.has<AnimatorComponent>()) result = {rig, child};
    });
    return ambiguous ? Selection{} : result;
}

inline void EndPreview(SkeletonInstance& rig) {
    rig.previewPlaying = false;
    rig.preview.reset();
}

inline Animator& Current(SkeletonInstance& rig) {
    return rig.preview ? *rig.preview : rig.animator;
}

inline Animator& Transport(SkeletonInstance& rig, bool runtime) {
    if (runtime) return rig.animator;
    if (!rig.preview) rig.preview.emplace(rig.animator);
    return *rig.preview;
}

inline void Seek(SkeletonInstance& rig, bool runtime, float seconds) {
    auto& a = Transport(rig, runtime);
    a.Pause();
    a.ResetTransient();
    a.currentTime = seconds;
    rig.previewPlaying = false;
}

// A blend tree uses its first sample as a clock, while events follow the
// dominant sample. Display keys and author markers in that clip's seconds.
struct Track {
    int clip;
    float clockLength;
    float clipLength;

    float ClipTime(float t) const {
        return clockLength > 0 ? std::clamp(t / clockLength, 0.f, 1.f) * clipLength : 0.f;
    }
    float ClockTime(float t) const {
        return clipLength > 0 ? std::clamp(t / clipLength, 0.f, 1.f) * clockLength : 0.f;
    }
};

inline Track ActiveTrack(const Animator& a, const SkeletonAsset& asset) {
    const auto motion = animator_detail::Resolve(a, asset.clips);
    const int dominant = motion.weight >= .5f ? motion.second : motion.first;
    return {dominant, motion.duration, animator_detail::Duration(asset.clips, dominant)};
}

inline void Timeline(SkeletonInstance& rig, int node, bool runtime) {
    using namespace editor_theme;
    const auto& a = Current(rig);
    const auto& asset = *rig.asset;
    const auto track = ActiveTrack(a, asset);
    if (!(track.clipLength > 0.f && track.clockLength > 0.f)) return;
    const auto& clip = asset.clips[track.clip];
    const auto start = ImGui::GetCursorScreenPos();
    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
    const float h = ImGui::GetTextLineHeight(), y = start.y + h * 1.4f, end = y + h * 2.f;
    ImGui::InvisibleButton("##scrub", {width, end - start.y});
    auto* draw = ImGui::GetWindowDrawList();
    auto x = [&](float t) { return start.x + width * std::clamp(t / clip.duration, 0.f, 1.f); };
    draw->AddRectFilled({start.x, y}, {start.x + width, end}, ColorU32(kHover), 2);
    const int ticks = std::clamp(static_cast<int>(width / (4.f * h)), 1, 16);
    for (int i = 0; i <= ticks; ++i) {
        const float t = clip.duration * (static_cast<float>(i) / ticks);
        const auto label = std::format("{:.2f}", t);
        draw->AddLine({x(t), y}, {x(t), end}, ColorU32(kMuted, .35f));
        draw->AddText({std::min(x(t), start.x + width - ImGui::CalcTextSize(label.c_str()).x), start.y},
                      ColorU32(kMuted), label.c_str());
    }
    // Draw one tick per screen pixel at most, even for densely baked clips.
    constexpr unsigned tracks[] = {kAxisX, kAxisY, kAxisZ};
    for (const auto& channel : clip.channels) {
        if (channel.nodeIndex != node || channel.path < 0 || channel.path > 2 ||
            channel.samplerIndex < 0 || channel.samplerIndex >= static_cast<int>(clip.samplers.size())) continue;
        const float row = y + (channel.path + .5f) * h * .5f;
        float last = start.x - 2;
        for (float t : clip.samplers[channel.samplerIndex].times) {
            const float key = x(t);
            if (key - last < 1) continue;
            draw->AddLine({key, row}, {key, row + h * .4f}, ColorU32(tracks[channel.path]), 2.f);
            last = key;
        }
    }
    const auto mouse = ImGui::GetMousePos();
    for (const auto& event : a.events) {
        if (event.animIndex != track.clip) continue;
        const float marker = x(event.time);
        draw->AddTriangleFilled({marker - 5, y}, {marker + 5, y}, {marker, y + 9}, ColorU32(kWarning));
        if (ImGui::IsItemHovered() && std::abs(marker - mouse.x) < 5)
            ImGui::SetTooltip("%s  %.3f s", event.name.c_str(), event.time);
    }
    if (ImGui::IsItemActive()) Seek(rig, runtime, std::clamp((mouse.x - start.x) / width, 0.f, 1.f) * track.clockLength);
    float time = track.ClipTime(Current(rig).currentTime);
    const float cursor = x(time);
    draw->AddLine({cursor, start.y}, {cursor, end}, ColorU32(kText), 2.f);
    ImGui::SetNextItemWidth(h * 7.f);
    if (ImGui::DragFloat("##seconds", &time, .001f, 0.f, clip.duration, "%.3f s", ImGuiSliderFlags_AlwaysClamp))
        Seek(rig, runtime, track.ClockTime(time));
    ImGui::SameLine();
    ImGui::TextDisabled("/ %.3f s", clip.duration);
    ImGui::SameLine();
    ImGui::TextDisabled("%s   %s", _SL("TRS keys"), NodeLabel(asset, node).c_str());
}

inline bool Events(SkeletonInstance& rig) {
    auto& events = rig.animator.events;
    const auto& live = Current(rig);
    const auto& asset = *rig.asset;
    const auto track = ActiveTrack(live, asset);
    if (track.clip >= 0 && ImGui::Button(_SL("Add event at cursor"))) {
        events.push_back({track.clip, track.ClipTime(live.currentTime), "Event"});
        // Keep a paused preview's cursor and markers in sync with the edited list.
        if (rig.preview) rig.preview->events = events;
    }
    ImGui::TextWrapped("%s", _SL("Events are emitted during Play. Preview only shows markers."));
    bool changed = false;
    for (int i = 0; i < static_cast<int>(events.size()); ++i) {
        auto& event = events[i];
        ImGui::PushID(i);
        ImGui::Separator();
        std::string name = event.name;
        if (ImGui::InputText(_SL("Event name"), &name) && ValidName(name)) {
            event.name = std::move(name);
            changed = true;
        }
        if (ClipCombo(_SL("Clip"), asset, event.animIndex)) {
            event.time = std::min(event.time, asset.clips[event.animIndex].duration);
            changed = true;
        }
        if (event.animIndex >= 0 && event.animIndex < static_cast<int>(asset.clips.size())) {
            float duration = asset.clips[event.animIndex].duration;
            ImGui::BeginDisabled(duration <= 0);
            changed |= ImGui::SliderFloat(_SL("Time (s)"), &event.time, 0.f, duration, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::EndDisabled();
        }
        const bool remove = ImGui::SmallButton(_SL("Remove event"));
        ImGui::PopID();
        if (remove) { events.erase(events.begin() + i); changed = true; break; }
    }
    return changed;
}

struct Window {
    bool open = false;
    bool focus = false;
    int node = -1;
    float fade = .2f;
    std::weak_ptr<SkeletonInstance> selected;
    std::string newParameter, newState;

    void Inspector(flecs::entity entity) {
        auto selection = Resolve(entity);
        if (!selection.rig || !selection.rig->asset) return;
        if (ImGui::Button(_SL("Animation Editor"))) open = focus = true;
        ImGui::SameLine();
        ImGui::Checkbox(_SL("Skeleton"), &selection.rig->showSkeleton);
    }

    void Overlay(flecs::entity entity, const glm::mat4& vp, ImVec2 origin, ImVec2 size) const {
        auto selection = Resolve(entity);
        if (!selection.rig || !selection.rig->asset || !selection.rig->showSkeleton ||
            !scene_hierarchy::Visible(selection.part)) return;
        DrawSkeleton(*selection.rig, selected.lock() == selection.rig ? node : -1,
                     scene_hierarchy::World(selection.part), vp, origin, size);
    }

    void Playback(SkeletonInstance& rig, bool runtime) {
        const auto& asset = *rig.asset;
        if (asset.clips.empty()) {
            ImGui::TextWrapped("%s", _SL("This skeleton has no clips. IK and rotation limits still apply."));
            return;
        }
        auto& a = Current(rig);
        const bool active = (runtime || rig.previewPlaying) && a.playing;
        const auto track = ActiveTrack(a, asset);
        ImGui::BeginDisabled(track.clip < 0 && !active);
        if (ImGui::Button(active ? _SL("Pause") : (runtime ? _SL("Play") : _SL("Preview")))) {
            auto& player = Transport(rig, runtime);
            player.playing = !active;
            rig.previewPlaying = !runtime && !active;
            if (!active && ((player.speed < 0 && player.currentTime <= 0) ||
                (player.speed >= 0 && player.currentTime >= track.clockLength))) player.Rewind(asset.clips);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (runtime) {
            if (ImGui::Button(_SL("Rewind"))) rig.animator.Rewind(asset.clips);
        } else {
            ImGui::BeginDisabled(!rig.preview);
            if (ImGui::Button(_SL("Stop Preview"))) EndPreview(rig);
            ImGui::EndDisabled();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 5.f);
        ImGui::DragFloat(_SL("Fade (s)"), &fade, .01f, 0.f, 60.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if (!runtime) {
            ImGui::TextDisabled("%s", rig.preview ? _SL("Preview controls are temporary.")
                                                : _SL("Editing startup playback."));
        }
        auto& player = Current(rig);
        int index = ActiveTrack(player, asset).clip;
        const bool playing = player.playing;
        const float seconds = (runtime || rig.previewPlaying) ? fade : 0.f;
        if (ClipCombo(_SL("Clip"), asset, index, true)) {
            player.Play(asset.clips, index, seconds);
            if (!runtime) player.playing = playing;
        }
        if (!player.states.empty()) {
            auto name = player.currentState;
            if (NameCombo(_SL("State"), player, name, false)) {
                player.PlayState(asset.clips, name, seconds);
                if (!runtime) player.playing = playing;
            }
        }
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.f);
        if (ImGui::DragFloat(_SL("Speed"), &player.speed, .01f, -10.f, 10.f, "%.2fx", ImGuiSliderFlags_AlwaysClamp)
            && !runtime && !rig.preview) player.Rewind(asset.clips);
        ImGui::SameLine();
        ImGui::BeginDisabled(!player.currentState.empty());
        ImGui::Checkbox(_SL("Loop"), &player.looping);
        ImGui::EndDisabled();
        if (!runtime && !rig.preview) {
            ImGui::SameLine();
            ImGui::Checkbox(_SL("Play on start"), &player.playing);
        }
        if (player.Fading()) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", _SL("Blending"));
        }
        Timeline(rig, node, runtime);
    }

    void Panel(const Selection& s, bool runtime, bool paused) {
        auto& rig = *s.rig;
        auto& a = rig.animator;
        const auto& asset = *rig.asset;
        ImGui::PushID(s.rig.get());
        ImGui::Checkbox(_SL("Skeleton"), &rig.showSkeleton);
        ImGui::SameLine();
        ImGui::TextDisabled("%s    %zu %s    %zu %s", s.part.name().c_str(), asset.nodes.size(), _SL("nodes"),
                            asset.clips.size(), _SL("clips"));
        if (runtime) ImGui::TextDisabled("%s", _SL("Runtime changes are discarded on Stop."));
        ImGui::BeginDisabled(paused);
        Playback(rig, runtime);
        if (ImGui::BeginTabBar("##animatorTabs")) {
            if (ImGui::BeginTabItem(_SL("Skeleton & IK"))) {
                DrawRig(rig, scene_hierarchy::World(s.part), node);
                ImGui::EndTabItem();
            }
            if (!asset.clips.empty() && ImGui::BeginTabItem(_SL("State machine"))) {
                bool changed = Parameters(a, Current(rig), newParameter);
                changed |= States(a, asset, newState);
                changed |= Transitions(a);
                if (changed) EndPreview(rig);
                ImGui::EndTabItem();
            }
            if (!asset.clips.empty() && ImGui::BeginTabItem(_SL("Events"))) {
                if (Events(rig) && rig.preview) rig.preview->events = a.events;
                ImGui::EndTabItem();
            }
            if (!asset.clips.empty() && ImGui::BeginTabItem(_SL("Root motion"))) {
                if (NodeCombo(_SL("Root node"), asset, a.rootMotionNode, true)) {
                    if (a.rootMotionNode < 0) a.extractRootRotation = false;
                    EndPreview(rig);
                }
                ImGui::BeginDisabled(a.rootMotionNode < 0);
                if (ImGui::Checkbox(_SL("Extract rotation"), &a.extractRootRotation)) EndPreview(rig);
                ImGui::EndDisabled();
                ImGui::TextWrapped("%s", _SL("Play applies extracted motion to the character. Preview keeps it in place."));
                const auto delta = Current(rig).rootDelta;
                ImGui::Text("%s   %.4f   %.4f   %.4f", _SL("Frame delta"), delta.x, delta.y, delta.z);
                if (a.rootMotionNode >= 0 && a.extractRootRotation) {
                    const auto angles = glm::degrees(glm::eulerAngles(Current(rig).rootRotationDelta));
                    ImGui::Text("%s   %.3f   %.3f   %.3f", _SL("Rotation delta (deg)"), angles.x, angles.y, angles.z);
                }
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }

    void Draw(flecs::entity entity, bool runtime, bool paused) {
        if (!open && selected.expired()) return;
        const auto s = open ? Resolve(entity) : Selection{};
        if (auto previous = selected.lock(); previous != s.rig) {
            if (previous) EndPreview(*previous);
            selected = s.rig;
            node = -1;
            newParameter.clear();
            newState.clear();
            if (s.rig && s.rig->asset && !s.rig->asset->skins.empty()) {
                const auto& joints = s.rig->asset->skins.front().joints;
                if (!joints.empty()) node = joints.front();
            }
        }
        if (!open) return;
        const float em = ImGui::GetFontSize();
        ImGui::SetNextWindowSize({em * 35.f, em * 31.f}, ImGuiCond_FirstUseEver);
        if (focus) { ImGui::SetNextWindowFocus(); focus = false; }
        const auto title = std::string(_SL("Animation Editor")) + "###AnimationEditor";
        if (ImGui::Begin(title.c_str(), &open)) {
            if (s.rig && s.rig->asset) Panel(s, runtime, paused);
            else ImGui::TextWrapped("%s", _SL("Select a skinned model or mesh. Drag a rigged GLB from Assets into the scene to add a character."));
        }
        ImGui::End();
        if (!open && s.rig) EndPreview(*s.rig);
    }
};
} // namespace engine::animation_editor
