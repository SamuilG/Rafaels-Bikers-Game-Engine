#pragma once

#include <functional>
#include <string>
#include <vector>
#include "ThirdParty/json/json.hpp"

namespace engine {

struct EditorSceneEntry {
    std::string id;
    std::string name;
};

struct GamePackageRequest {
    std::string sceneId;
    std::string name;
    std::string outputDirectory;
    bool zip = true;
    bool reusePlayer = false;
};

struct GamePackageStatus {
    enum Step { Failed = -1, Idle, Reading, Building, Staging, Validating, Archiving, Complete };
    Step step = Idle;
    std::string error;
    std::string output;
    std::string executable;
    std::string log;
    bool Running() const { return step > Idle && step < Complete; }
};

struct EditorRecentProject {
    std::string path;
    std::string name;
    std::string startupScene;
    std::vector<EditorSceneEntry> scenes;
    std::string error;
};

struct LocalPlayStatus {
    enum Step { Idle, Starting, Connected, Stopping };
    Step step = Idle;
    std::string error;
};

// The editor submits host actions; it never destroys/reloads an Application
// from inside a render frame. Empty callback results mean success.
struct EditorProjectActions {
    std::string projectName;
    std::string projectFile;
    std::string snapshotFile;
    std::string exampleProjectFile;
    std::string error;
    bool genericScene = false;
    // An empty scene ID opens the startup scene.
    std::function<std::string(const std::string&, const std::string&)> openProject;
    std::function<std::vector<EditorRecentProject>()> listRecentProjects;
    // A successful save binds this session to the chosen descriptor without
    // destroying its authoring world or changing the active asset directory.
    std::function<std::string(const std::string&, const nlohmann::json&)> saveProject;
    // Scene IDs are independent of display names. Only changing the editing
    // world (open/new) needs the host to restart after the frame.
    std::vector<EditorSceneEntry> scenes;
    std::string activeScene;
    std::string startupScene;
    std::function<std::string(const std::string&)> openScene;
    std::function<std::string(const std::string&)> newScene;
    std::function<std::string(const std::string&, const nlohmann::json&)> saveSceneAs;
    std::function<std::string()> setStartupScene;
    std::function<void()> closeProject;
    std::function<std::string()> runProject;
    // Optional standalone multiplayer test, owned by the editor host.
    std::function<std::string()> startLocalPlay;
    std::function<void()> stopLocalPlay;
    std::function<LocalPlayStatus()> pollLocalPlay;
    std::string packageDirectory;
    std::function<void(const GamePackageRequest&)> packageGame;
    std::function<const GamePackageStatus&()> packageStatus;
    std::function<std::string()> choosePackageDirectory;
    std::function<void(const std::string&)> showPackagePath;
};

} // namespace engine
