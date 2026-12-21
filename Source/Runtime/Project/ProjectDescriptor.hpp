#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>
#include "ThirdParty/json/json.hpp"
#include "SceneSnapshotValidation.hpp"
#include "SceneDocumentValidation.hpp"
#include "SkyboxAsset.hpp"

namespace engine {

inline std::string ProjectPathText(const std::filesystem::path& path) {
    const auto utf8 = path.generic_u8string();
    return std::string(utf8.begin(), utf8.end());
}

// The scene filename is stable across display-name edits and project copies.
// Resolve this before renderer initialization so the sky and IBL use the same map.
inline std::filesystem::path SceneSkyboxPath(const std::filesystem::path& assets,
    const std::filesystem::path& scene) {
    const auto folder = assets / "Skybox";
    if (ProjectPathText(scene.filename()).ends_with(".scene.json")) {
        auto candidate = folder / scene.stem().stem();
        candidate += ".png";
        if (std::filesystem::is_regular_file(candidate)) return candidate;
    }
    return folder / "StandardCubeMap.png";
}

struct ProjectScene {
    std::string id;
    std::string name;
    std::filesystem::path path;
    bool nativeSnapshot = false;
    bool operator==(const ProjectScene&) const = default;
};

inline std::string SceneNameKey(std::string name) {
    for (char& ch : name)
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    return name;
}

inline std::string NormalizeSceneName(std::string name) {
    name.erase(0, name.find_first_not_of(' '));
    name.erase(name.find_last_not_of(' ') + 1);
    if (name.empty() || name == "." || name == ".." || name.size() > 128 ||
        name.find_first_of("/\\") != std::string::npos || name.find("##") != std::string::npos ||
        std::any_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; }))
        throw std::runtime_error("Enter a scene name up to 128 UTF-8 bytes without slashes, control characters or ##.");
    return name;
}

// A project selects a generic scene or a registered native module and its data.
// Loading this document performs no scene mutation or working-directory change.
struct ProjectDescriptor {
    std::string name;
    std::string contentModule;
    std::string startupScene;
    std::filesystem::path filePath;
    std::filesystem::path assetRoot;
    // Always the startup scene (or native snapshot), even while editing another scene.
    std::filesystem::path snapshotPath;
    std::vector<ProjectScene> scenes;
    // Optional executable-registered gameplay for a document-backed project.
    std::string runtimeModule;

    const ProjectScene& Scene(const std::string& id) const {
        for (const auto& scene : scenes) if (scene.id == id) return scene;
        throw std::runtime_error("Unknown project scene: " + id);
    }

    nlohmann::json ReadScene(const std::string& id) const {
        const auto& scene = Scene(id);
        if (scene.nativeSnapshot) throw std::runtime_error("Expected a scene document, got a native snapshot.");
        try {
            std::ifstream input(scene.path);
            if (!input) throw std::runtime_error("Cannot read the scene file.");
            auto document = nlohmann::json::parse(input);
            ValidateSceneDocumentAssets(document, assetRoot);
            return document;
        } catch (const std::exception& error) {
            throw std::runtime_error("Invalid scene " + scene.name + " (" + ProjectPathText(scene.path) + "): " + error.what());
        }
    }

    // Storage also needs to check ownership when repairing a missing or invalid
    // scene. Validate the catalog here without opening any scene documents.
    static ProjectDescriptor LoadMetadata(const std::filesystem::path& path) {
        namespace fs = std::filesystem;
        ProjectDescriptor project;
        project.filePath = fs::weakly_canonical(fs::absolute(path));
        std::ifstream stream(project.filePath);
        if (!stream) throw std::runtime_error("Cannot open project: " + ProjectPathText(project.filePath));
        nlohmann::json document;
        try {
            document = nlohmann::json::parse(stream);
        } catch (const nlohmann::json::exception& error) {
            throw std::runtime_error("Invalid project JSON in " + ProjectPathText(project.filePath) + ": " + error.what());
        }
        if (!document.is_object() || !document.contains("schemaVersion") ||
            !document["schemaVersion"].is_number_integer() ||
            (document["schemaVersion"] != 1 && document["schemaVersion"] != 2))
            throw std::runtime_error("Unsupported project format.");
        const auto text = [&](const char* key) {
            if (!document.contains(key) || !document[key].is_string())
                throw std::runtime_error(std::string("Project requires a string field: ") + key);
            const auto value = document[key].get<std::string>();
            if (value.find_first_not_of(" \t\r\n") == std::string::npos || value.find('\0') != std::string::npos)
                throw std::runtime_error(std::string("Project field cannot be empty: ") + key);
            return value;
        };
        project.name = text("name");
        project.contentModule = text("contentModule");
        if (document.contains("runtimeModule")) project.runtimeModule = text("runtimeModule");
        project.startupScene = text("startupScene");
        const fs::path assets = fs::u8path(text("assetRoot"));
        if (assets.has_root_path())
            throw std::runtime_error("assetRoot must be relative to the project file.");
        const auto directory = project.filePath.parent_path();
        project.assetRoot = fs::weakly_canonical(directory / assets);
        if (project.assetRoot.filename() != "Assets" || !fs::is_directory(project.assetRoot / "Shaders"))
            throw std::runtime_error("Project assetRoot must point to an existing Assets directory with Shaders.");
        if (project.contentModule == "scene") {
            const auto relativeAssets = project.assetRoot.lexically_relative(directory);
            if (relativeAssets.empty() || *relativeAssets.begin() == "..")
                throw std::runtime_error("Generic project Assets must be inside its project directory.");
        }
        if (document["schemaVersion"] == 2) {
            if (document.contains("sceneSnapshot") ||
                !document.contains("scenes") || !document["scenes"].is_array() || document["scenes"].empty())
                throw std::runtime_error("Version 2 requires a non-empty scenes list and no sceneSnapshot field.");
            const bool generic = project.contentModule == "scene";
            const auto sceneRoot = (generic ? project.assetRoot.parent_path() : directory) / "Scenes";
            if (fs::weakly_canonical(sceneRoot) != sceneRoot)
                throw std::runtime_error("The scene folder must be inside the project package.");
            std::set<std::string> ids, names, files;
            for (const auto& value : document["scenes"]) {
                if (!value.is_object() || !value.contains("id") || !value.contains("name") || !value.contains("path") ||
                    !value["name"].is_string() || !value["path"].is_string())
                    throw std::runtime_error("Every scene needs an id, name and path.");
                const auto id = scene_document_detail::Id(value["id"], "scene.id");
                const auto name = NormalizeSceneName(value["name"].get<std::string>());
                const auto raw = value["path"].get<std::string>();
                const auto relative = fs::u8path(raw);
                const auto file = ProjectPathText(relative.filename());
                const auto kind = value.value("kind", "document");
                const bool snapshot = kind == "snapshot";
                if (kind != "document" && (!snapshot || generic))
                    throw std::runtime_error("Unsupported scene kind for this project: " + kind);
                const std::string suffix = snapshot ? ".snapshot.json" : ".scene.json";
                if (raw.find('\0') != std::string::npos || raw.find(':') != std::string::npos ||
                    relative.has_root_path() || directory / relative.parent_path() != sceneRoot ||
                    !file.ends_with(suffix) || file.size() <= suffix.size() ||
                    fs::is_symlink(directory / relative) || fs::is_directory(directory / relative))
                    throw std::runtime_error("Expected a " + suffix + " file directly inside the project's Scenes folder.");
                if (!ids.insert(id).second || !names.insert(SceneNameKey(name)).second ||
                    !files.insert(SceneNameKey(file)).second)
                    throw std::runtime_error("Scene IDs, names and file paths must be unique.");
                project.scenes.push_back({id, name, directory / relative, snapshot});
            }
            project.snapshotPath = project.Scene(project.startupScene).path;
            return project;
        }
        if (document.contains("scenes"))
            throw std::runtime_error("A scene list requires project schemaVersion 2.");
        const fs::path snapshot = fs::u8path(document.contains("sceneSnapshot")
            ? text("sceneSnapshot") : std::string("Scenes/Main.snapshot.json"));
        if (snapshot.has_root_path())
            throw std::runtime_error("sceneSnapshot must be relative to the project file.");
        project.snapshotPath = fs::weakly_canonical(directory / snapshot);
        const auto relative = project.snapshotPath.lexically_relative(directory);
        if (relative.empty() || relative == "." || *relative.begin() == ".." || fs::is_directory(project.snapshotPath))
            throw std::runtime_error("sceneSnapshot must be a file inside the project directory.");
        if (project.contentModule == "scene") {
            if (project.startupScene != "main")
                throw std::runtime_error("Version 1 scene projects require startupScene main.");
            project.scenes.push_back({"main", "Main", project.snapshotPath});
        }
        return project;
    }

    // Native factories can build the original level before any overrides have been saved.
    static void ValidateOptionalSnapshot(const std::filesystem::path& path) {
        if (!std::filesystem::exists(path)) return;
        try {
            std::ifstream stream(path);
            if (!stream) throw std::runtime_error("Cannot read the snapshot file.");
            ValidateSceneSnapshot(nlohmann::json::parse(stream));
        } catch (const std::exception& error) {
            throw std::runtime_error("Invalid scene snapshot " + ProjectPathText(path) + ": " + error.what());
        }
    }

    static ProjectDescriptor Load(const std::filesystem::path& path) {
        auto project = LoadMetadata(path);
        // A broken side level should not prevent the startup level from opening.
        if (project.scenes.empty() || project.Scene(project.startupScene).nativeSnapshot)
            ValidateOptionalSnapshot(project.snapshotPath);
        else
            project.ReadScene(project.startupScene);
        return project;
    }
};

} // namespace engine
