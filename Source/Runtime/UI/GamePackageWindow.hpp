#pragma once
#ifndef STEER_PLAYER_ONLY
#include "../Project/EditorProjectActions.hpp"
#include "../Project/ProjectDescriptor.hpp"
#include "SwitchLanguage.hpp"
#include <imgui.h>
#include "ThirdParty/imgui/misc/cpp/imgui_stdlib.h"

namespace engine {

// Pure editor UI. The host owns the platform picker, process and progress report.
struct GamePackageWindow {
    using Status = GamePackageStatus;
    GamePackageRequest request;
    std::string projectFile, error;
    bool open = false;
    bool tracking = false;

    static const char* StepText(Status::Step step) {
        switch (step) {
        case Status::Reading: return _SL("Reading project and scene");
        case Status::Building: return _SL("Building Windows player");
        case Status::Staging: return _SL("Collecting game assets");
        case Status::Validating: return _SL("Checking standalone game");
        case Status::Archiving: return _SL("Creating and verifying ZIP");
        case Status::Complete: return _SL("Package ready");
        case Status::Failed: return _SL("Packaging failed");
        default: return "";
        }
    }

    void Show(const EditorProjectActions& project) {
        if (projectFile != project.projectFile) {
            projectFile = project.projectFile;
            request = {project.activeScene, ProjectPathText(std::filesystem::u8path(projectFile).stem()),
                       project.packageDirectory, true};
        }
        open = true;
        error.clear();
    }

    template<class Save>
    void Draw(EditorProjectActions& project, const Status& status, bool editable, const Save& save) {
        const auto size = ImGui::GetFontSize();
        const auto width = std::min(size * 34.f, ImGui::GetMainViewport()->WorkSize.x - 12.f);
        ImGui::SetNextWindowSize({width, 0.f});
        const std::string title = std::string(_SL("Package Game")) + "###GamePackage";
        if (!ImGui::Begin(title.c_str(), &open, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::End();
            return;
        }
        const auto invoke = [&](auto action) {
            error.clear();
            try { action(); }
            catch (const std::exception& ex) { error = ex.what(); }
        };
        const auto pathButton = [&](const char* label, const std::string& path) {
            if (ImGui::Button(label)) invoke([&] { project.showPackagePath(path); });
        };
        ImGui::PushTextWrapPos(0.f);
        ImGui::TextUnformatted(project.projectName.c_str());
        ImGui::TextDisabled("%s", _SL("Windows x64  /  Release  /  Standalone"));
        ImGui::Separator();
        if (!status.Running()) {
            const char* selected = request.sceneId.c_str();
            for (const auto& entry : project.scenes)
                if (entry.id == request.sceneId) selected = entry.name.c_str();
            ImGui::TextUnformatted(_SL("Scene to package"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##Scene", selected)) {
                for (const auto& entry : project.scenes) {
                    ImGui::PushID(entry.id.c_str());
                    if (ImGui::Selectable(entry.name.c_str(), entry.id == request.sceneId))
                        request.sceneId = entry.id;
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::TextUnformatted(_SL("Game name"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputText("##GameName", &request.name);
            ImGui::TextUnformatted(_SL("Output folder"));
            const char* browse = _SL("Browse...");
            ImGui::SetNextItemWidth(-ImGui::CalcTextSize(browse).x - 2 * ImGui::GetStyle().FramePadding.x -
                                    ImGui::GetStyle().ItemSpacing.x);
            ImGui::InputText("##OutputFolder", &request.outputDirectory);
            ImGui::SameLine();
            if (ImGui::Button(browse)) invoke([&] {
                auto folder = project.choosePackageDirectory();
                if (!folder.empty()) request.outputDirectory = std::move(folder);
            });
            ImGui::Checkbox(_SL("Also create a ZIP archive"), &request.zip);
            ImGui::Checkbox(_SL("Reuse compiled player and shaders"), &request.reusePlayer);
            if (request.reusePlayer)
                ImGui::TextDisabled("%s", _SL("Use for content changes only. Code and shaders will not be rebuilt."));
            ImGui::TextDisabled("%s", _SL("Each build creates a new folder. Only saved content is packaged."));
            if (!editable) ImGui::TextUnformatted(_SL("Stop Play mode before packaging."));
            ImGui::Spacing();
            ImGui::BeginDisabled(!editable || request.name.empty() || request.outputDirectory.empty());
            const auto start = [&](bool saveFirst) {
                invoke([&] {
                    if (saveFirst && !save()) return;
                    project.packageGame(request);
                    tracking = true;
                });
            };
            if (request.sceneId == project.activeScene) {
                if (ImGui::Button(_SL("Save and Package"))) start(true);
                ImGui::SameLine();
            }
            if (ImGui::Button(_SL("Package Saved Scene"))) start(false);
            ImGui::EndDisabled();
        }
        if (status.step != Status::Idle) {
            ImGui::Separator();
            ImGui::TextUnformatted(StepText(status.step));
            if (status.Running()) {
                ImGui::ProgressBar(float(status.step) / float(Status::Complete), ImVec2(-FLT_MIN, 0), "");
                ImGui::TextDisabled("%s", _SL("You can close this window while the build runs."));
            } else if (status.step == Status::Complete) {
                ImGui::TextUnformatted(status.executable.c_str());
                pathButton(_SL("Open Output Folder"), status.output);
                ImGui::SameLine();
            } else {
                ImGui::TextUnformatted(status.error.c_str());
            }
            pathButton(_SL("Open Build Log"), status.log);
        }
        if (!error.empty()) ImGui::TextColored(ImVec4(0.9f, 0.3f, 0.15f, 1.f), "%s", error.c_str());
        ImGui::PopTextWrapPos();
        ImGui::End();
    }
};
}
#endif
