#pragma once

#include "ProjectDescriptor.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <optional>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace engine {
namespace project_storage {
namespace fs = std::filesystem;

inline bool Within(const fs::path& child, const fs::path& parent) {
    const auto relative = fs::weakly_canonical(child).lexically_relative(fs::weakly_canonical(parent));
    return !relative.empty() && *relative.begin() != "..";
}

inline void WriteJson(const fs::path& path, const nlohmann::json& value) {
    fs::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) throw std::runtime_error("Cannot write " + ProjectPathText(path));
    stream << value.dump(2) << '\n';
    stream.close();
    if (!stream) throw std::runtime_error("Could not finish writing " + ProjectPathText(path));
}

inline void ReplaceFile(const fs::path& source, const fs::path& target) {
#ifdef _WIN32
    if (!MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Cannot replace " + ProjectPathText(target) +
            " (Windows error " + std::to_string(GetLastError()) + ").");
#else
    fs::rename(source, target);
#endif
}

namespace detail {
enum class Change { Save, Add, Startup };

inline nlohmann::json Manifest(const ProjectDescriptor& project) {
    const auto relative = [&](const fs::path& path) {
        return ProjectPathText(path.lexically_relative(project.filePath.parent_path()));
    };
    nlohmann::json manifest{
        {"name", project.name}, {"contentModule", "scene"},
        {"startupScene", project.startupScene}, {"assetRoot", relative(project.assetRoot)}
    };
    if (!project.runtimeModule.empty()) manifest["runtimeModule"] = project.runtimeModule;
    // Keep single Main projects readable by earlier releases until the first
    // additional level is created. Never write two sources of scene selection.
    if (project.scenes.size() == 1 && project.startupScene == "main" &&
        project.scenes.front().name == "Main" && project.scenes.front().path.filename() == "Main.scene.json") {
        manifest["schemaVersion"] = 1;
        manifest["sceneSnapshot"] = relative(project.scenes.front().path);
    } else {
        manifest["schemaVersion"] = 2;
        auto& scenes = manifest["scenes"] = nlohmann::json::array();
        for (const auto& entry : project.scenes)
            scenes.push_back({{"id", entry.id}, {"name", entry.name}, {"path", relative(entry.path)}});
    }
    return manifest;
}

inline ProjectScene AllocateScene(const ProjectDescriptor& project, const std::string& requested) {
    const auto name = NormalizeSceneName(requested);
    const auto key = SceneNameKey(name);
    std::set<std::string> used;
    for (const auto& entry : project.scenes) {
        if (SceneNameKey(entry.name) == key)
            throw std::runtime_error("A scene with this name already exists. Choose another name.");
        used.insert(entry.id);
        used.insert(SceneNameKey(ProjectPathText(entry.path.filename())));
    }
    // Display names never become paths. Skip both registered IDs and any
    // unregistered files a user may already have put in the scene directory.
    for (size_t index = project.scenes.size() + 1; ; ++index) {
        const auto id = "scene-" + std::to_string(index);
        const auto filename = id + ".scene.json";
        const auto path = project.assetRoot.parent_path() / "Scenes" / filename;
        if (!used.contains(id) && !used.contains(filename) && !fs::exists(path) && !fs::is_symlink(path))
            return {id, name, path};
    }
}

// Files are staged before modifying the destination. Existing files are backed
// up, the descriptor is committed last, and failed commits restore prior files.
// Only our own newly-created staging/package directories are removed on error.
inline ProjectDescriptor Commit(const fs::path& requested, const fs::path& activeAssets,
    const ProjectDescriptor* current, Change change, const std::string& selection,
    const nlohmann::json& scene) {
    const auto descriptor = fs::weakly_canonical(fs::absolute(requested));
    auto extension = ProjectPathText(descriptor.extension());
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    if (extension != ".steerproj") throw std::runtime_error("Choose a .steerproj filename.");
    if (!fs::is_directory(descriptor.parent_path()))
        throw std::runtime_error("The selected project directory does not exist.");
    const auto source = fs::weakly_canonical(fs::absolute(activeAssets));
    if (!fs::is_directory(source / "Shaders"))
        throw std::runtime_error("The active Assets directory has no Shaders directory.");
    if (change != Change::Startup) ValidateSceneDocumentAssets(scene, source);
    if (Within(descriptor, source))
        throw std::runtime_error("Choose a project location outside the active Assets directory.");
    const auto packageName = descriptor.stem().native() + fs::path(".steer").native();
    const auto package = descriptor.parent_path() / packageName;
    const auto marker = package / ".steer-project.json";
    const nlohmann::json ownership = {{"schemaVersion", 1}, {"project", ProjectPathText(descriptor.filename())}};
    const bool newPackage = !fs::exists(package);
    if (!newPackage) {
        if (fs::is_symlink(package) || !fs::is_regular_file(marker))
            throw std::runtime_error("The companion .steer folder already exists and is not owned by this project. Choose another filename.");
        std::ifstream markerStream(marker);
        if (!markerStream || nlohmann::json::parse(markerStream) != ownership)
            throw std::runtime_error("The companion .steer folder belongs to another project. Choose another filename.");
    }
    const auto sceneRoot = package / "Scenes";
    std::optional<ProjectDescriptor> existing;
    if (fs::exists(descriptor)) {
        existing = ProjectDescriptor::LoadMetadata(descriptor);
        if (newPackage || existing->contentModule != "scene" || existing->assetRoot != package / "Assets" ||
            fs::weakly_canonical(sceneRoot) != sceneRoot)
            throw std::runtime_error("This file is not an editable scene project created by Save Project As. Choose another filename.");
        for (const auto& entry : existing->scenes)
            if (entry.path.parent_path() != sceneRoot || !ProjectPathText(entry.path).ends_with(".scene.json"))
                throw std::runtime_error("Save this project under a new name to use the standard Scenes directory.");
    }
    else if (!newPackage) {
        throw std::runtime_error("A companion .steer folder already exists without its project file. Choose another filename.");
    }
    const bool inPlace = current && descriptor == current->filePath;
    if (current && current->contentModule != "scene")
        throw std::runtime_error("Only generic scene projects support multiple scenes.");
    if (inPlace && (!existing || existing->scenes != current->scenes || existing->startupScene != current->startupScene))
        throw std::runtime_error("The project scene list changed on disk. Reopen it or save to a new project file.");

    ProjectDescriptor target;
    target.filePath = descriptor;
    target.name = inPlace ? current->name : ProjectPathText(descriptor.stem());
    target.contentModule = "scene";
    target.assetRoot = package / "Assets";
    target.startupScene = current ? current->startupScene : "main";
    if (current) {
        target.runtimeModule = current->runtimeModule;
        target.scenes = current->scenes;
        if (!inPlace) for (auto& entry : target.scenes) {
            const auto file = entry.path.filename();
            entry.path = sceneRoot / (ProjectPathText(file).ends_with(".scene.json") ? file : fs::path("Main.scene.json"));
        }
    } else target.scenes.push_back({"main", "Main", sceneRoot / "Main.scene.json"});
    if (existing && !inPlace && existing->scenes != target.scenes)
        throw std::runtime_error("The destination contains a different set of scenes. Choose another project filename.");

    std::string activeId = selection;
    if (change == Change::Add) {
        target.scenes.push_back(AllocateScene(target, selection));
        activeId = target.scenes.back().id;
    } else if (change == Change::Startup) {
        current->ReadScene(selection);
        target.startupScene = selection;
    }
    const auto& active = target.Scene(activeId);
    static std::atomic<unsigned long long> sequence{0};
    const auto token = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
        "-" + std::to_string(sequence.fetch_add(1));
    const auto staging = descriptor.parent_path() / (".steer-save-" + token);
    if (!fs::create_directory(staging)) throw std::runtime_error("Could not create a unique project staging directory.");
    struct Replacement {
        fs::path staged;
        fs::path target;
        fs::path backup;
        bool installed = false;
        bool hadOriginal = false;
    };
    std::vector<Replacement> replacements;
    const auto stageJson = [&](const fs::path& relative, const fs::path& target, const nlohmann::json& value) {
        const auto file = staging / "files" / relative;
        WriteJson(file, value);
        replacements.push_back({file, target});
    };
    bool packageCreated = false;
    try {
        const auto destinationAssets = package / "Assets";
        if (change != Change::Startup && source != fs::weakly_canonical(destinationAssets)) {
            for (const auto& item : fs::recursive_directory_iterator(source)) {
                if (item.is_symlink())
                    throw std::runtime_error("Project packaging requires regular asset files; symbolic link: " + ProjectPathText(item.path()));
                if (!item.is_regular_file()) continue;
                const auto relative = item.path().lexically_relative(source);
                const auto target = destinationAssets / relative;
                if (fs::exists(target) && (fs::is_symlink(target) || !fs::is_regular_file(target)))
                    throw std::runtime_error("Asset destination is not a regular file: " + ProjectPathText(target));
                // Copies retain timestamps, so later saves only stage changed/new assets.
                if (fs::is_regular_file(target) && fs::file_size(target) == item.file_size() &&
                    fs::last_write_time(target) == item.last_write_time()) continue;
                const auto staged = staging / "files/Assets" / relative;
                fs::create_directories(staged.parent_path());
                fs::copy_file(item.path(), staged);
                fs::last_write_time(staged, item.last_write_time());
                replacements.push_back({staged, target});
            }
        }
        if (change != Change::Startup)
            stageJson(fs::path("Scenes") / active.path.filename(), active.path, scene);
        // Save Project As carries the inactive scenes too. Never rewrite their
        // files on ordinary Save or Save Scene As.
        if (current && !inPlace) {
            for (const auto& entry : target.scenes) {
                if (entry.id == activeId) continue;
                auto other = current->ReadScene(entry.id);
                if (source != current->assetRoot) ValidateSceneDocumentAssets(other, source);
                stageJson(fs::path("Scenes") / entry.path.filename(), entry.path, other);
            }
        }
        if (newPackage) stageJson("owner.json", marker, ownership);
        stageJson("project.steerproj", descriptor, Manifest(target)); // Commit the entry point last.
        if (newPackage) {
            packageCreated = fs::create_directory(package);
            if (!packageCreated) throw std::runtime_error("The project destination changed during save. Choose another filename.");
        }
        fs::create_directories(package / "Assets/Shaders");
        fs::create_directory(staging / "backup");
        for (std::size_t index = 0; index < replacements.size(); ++index) {
            auto& replacement = replacements[index];
            if (replacement.target != descriptor && !Within(replacement.target, package))
                throw std::runtime_error("An asset destination escapes the project directory.");
            fs::create_directories(replacement.target.parent_path());
            replacement.hadOriginal = fs::exists(replacement.target);
            if (replacement.hadOriginal) {
                if (fs::is_symlink(replacement.target) || !fs::is_regular_file(replacement.target))
                    throw std::runtime_error("Cannot overwrite a non-file project destination.");
                replacement.backup = staging / "backup" / std::to_string(index);
                fs::copy_file(replacement.target, replacement.backup);
                fs::last_write_time(replacement.backup, fs::last_write_time(replacement.target));
            }
            ReplaceFile(replacement.staged, replacement.target);
            replacement.installed = true;
        }
        const auto saved = ProjectDescriptor::LoadMetadata(descriptor);
        if (change != Change::Startup) saved.ReadScene(activeId);
        if (current && !inPlace) {
            for (const auto& entry : saved.scenes)
                if (entry.id != activeId) saved.ReadScene(entry.id);
        }
        std::error_code ignored;
        fs::remove_all(staging, ignored);
        return saved;
    }
    catch (const std::exception& error) {
        std::string failure = error.what();
        bool restored = true;
        for (auto it = replacements.rbegin(); it != replacements.rend(); ++it) {
            if (!it->installed) continue;
            try {
                if (it->hadOriginal) ReplaceFile(it->backup, it->target);
                else fs::remove(it->target);
            }
            catch (const std::exception& rollbackError) {
                restored = false;
                failure += " Restore failed: " + std::string(rollbackError.what());
            }
        }
        std::error_code ignored;
        if (restored) {
            if (packageCreated) fs::remove_all(package, ignored);
            fs::remove_all(staging, ignored);
        }
        else failure += " Recovery files were kept in " + ProjectPathText(staging);
        throw std::runtime_error(failure);
    }
}
} // namespace detail

// A native module owns its descriptor and shared asset tree. Only replace the
// selected document, keeping its catalog, other levels and snapshots intact.
inline void SaveNativeScene(const ProjectDescriptor& current, const std::string& id, const nlohmann::json& scene) {
    const auto onDisk = ProjectDescriptor::LoadMetadata(current.filePath);
    const auto& target = onDisk.Scene(id);
    if (current.contentModule == "scene" || current.contentModule != onDisk.contentModule ||
        current.assetRoot != onDisk.assetRoot || current.Scene(id) != target || target.nativeSnapshot)
        throw std::runtime_error("The active project scene changed on disk. Reopen it before saving.");
    ValidateSceneDocumentAssets(scene, onDisk.assetRoot);
    const auto staging = target.path.parent_path() /
        (".steer-save-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(staging)) throw std::runtime_error("Cannot stage the scene file.");
    std::error_code ignored;
    const auto file = staging / target.path.filename();
    try {
        WriteJson(file, scene);
        ReplaceFile(file, target.path);
    } catch (...) {
        fs::remove(file, ignored);
        fs::remove(staging, ignored);
        throw;
    }
    fs::remove(staging, ignored);
}

inline ProjectDescriptor Save(const fs::path& requested, const fs::path& activeAssets,
    const nlohmann::json& scene, const ProjectDescriptor* current = nullptr, const std::string& activeId = "main") {
    return detail::Commit(requested, activeAssets, current, detail::Change::Save, activeId, scene);
}

inline ProjectDescriptor AddScene(const ProjectDescriptor& current, const fs::path& activeAssets,
    const std::string& name, const nlohmann::json& scene) {
    return detail::Commit(current.filePath, activeAssets, &current, detail::Change::Add, name, scene);
}

// Save Scene As changes the filename without reopening the world. If the
// original relied on a filename match, pin that resource in the new scene.
// New Scene and ordinary saves keep their automatic lookup behavior.
inline std::pair<ProjectDescriptor, std::string> SaveSceneAs(const ProjectDescriptor& current,
    const fs::path& activeAssets, const std::string& originalId, const std::string& name, const nlohmann::json& scene) {
    const auto settings = ReadSceneRenderSettings(scene);
    if (settings && settings->environment.atmosphere.enabled)
        return {AddScene(current, activeAssets, name, scene), std::string{}};
    const auto skybox = SceneSkyboxPath(activeAssets, current.Scene(originalId).path);
    if ((!settings || settings->environment.skyboxAsset.empty()) &&
        skybox != SceneSkyboxPath(activeAssets, detail::AllocateScene(current, name).path)) {
        auto copy = scene;
        auto asset = ProjectPathText(skybox.lexically_relative(activeAssets));
        copy[kSceneRenderSettings]["environment"]["skyboxAsset"] = asset;
        return {AddScene(current, activeAssets, name, copy), std::move(asset)};
    }
    return {AddScene(current, activeAssets, name, scene), std::string{}};
}

inline ProjectDescriptor SetStartupScene(const ProjectDescriptor& current, const std::string& id) {
    return detail::Commit(current.filePath, current.assetRoot, &current, detail::Change::Startup, id, {});
}
} // namespace project_storage
} // namespace engine
