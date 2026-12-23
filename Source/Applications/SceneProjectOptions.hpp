#pragma once

#include "Runtime/Project/GenericProject.hpp"
#include "Projects/Badminton/BadmintonProject.hpp"

namespace engine::apps {

// Scene documents opt into statically linked game code. Never load a path from the project.
inline ApplicationOptions SceneProjectOptions(const ProjectDescriptor& project, bool editor,
    const std::string& editingScene = {}) {
    auto options = GenericProjectOptions(project, editor, editingScene);
    if (project.runtimeModule.empty()) return options;
    if (project.runtimeModule != "badminton")
        throw std::runtime_error("Unregistered scene runtime: " + project.runtimeModule);
    const auto& active = editor && !editingScene.empty() ? editingScene : project.startupScene;
    if (active == "main")
        options.createRuntimeScene = ::badminton::createMatchScene;
    else if (active == "level2")
        options.createRuntimeScene = ::badminton::createRacketScene;
    return options;
}

}
