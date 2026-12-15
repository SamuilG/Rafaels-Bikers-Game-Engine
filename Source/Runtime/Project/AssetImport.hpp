#pragma once

#include "ProjectDescriptor.hpp"
#include <atomic>
#include <chrono>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace engine::asset_import {
namespace fs = std::filesystem;

namespace detail {
inline bool Within(const fs::path& path, const fs::path& root) {
    const auto relative = path.lexically_relative(root);
    return !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
}

inline bool EntryExists(const fs::path& path) {
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (status.type() == fs::file_type::not_found) return false;
    if (error) throw std::runtime_error("Could not check asset destination " + ProjectPathText(path));
    return fs::exists(status);
}

inline fs::path CreateStaging(const fs::path& destination) {
    static std::atomic<uint64_t> sequence{0};
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    for (int tries = 0; tries < 100; ++tries) {
        const auto staging = destination / (".steer-import-" + std::to_string(now) + "-" + std::to_string(sequence++));
        if (fs::create_directory(staging)) return staging;
    }
    throw std::runtime_error("Could not create a staging folder in " + ProjectPathText(destination));
}

struct StagingCleanup {
    fs::path path;
    ~StagingCleanup() {
        // Remove only the private staging directory created by this import.
        std::error_code error;
        const auto canonical = fs::canonical(path, error);
        if (!error && canonical == path) fs::remove_all(canonical, error);
    }
};

inline void StageFile(const fs::path& source, const fs::path& staged) {
    fs::create_directories(staged.parent_path());
    std::error_code error;
    if (!fs::copy_file(source, staged, error))
        throw std::runtime_error("Could not copy asset " + ProjectPathText(source) + " (error " + std::to_string(error.value()) + ").");
    // Imports should be editable and private staging must stay removable even
    // when the selected source was read-only (e.g. copied from source control).
    fs::permissions(staged, fs::perms::owner_write, fs::perm_options::add);
}

inline bool Publish(const fs::path& staged, const fs::path& target) {
    if (EntryExists(target)) return false;
#ifdef _WIN32
    if (MoveFileExW(staged.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
    const auto error = static_cast<int>(GetLastError());
    if (EntryExists(target)) return false;
#else
    std::error_code publishError;
    if (fs::is_directory(staged)) {
        // Reserve the name before rename, which can replace an empty directory
        // on POSIX. An existing file or directory must never be taken over.
        if (!fs::create_directory(target, publishError)) {
            if (!publishError || EntryExists(target)) return false;
        } else {
            fs::rename(staged, target, publishError);
            if (!publishError) return true;
            std::error_code ignored;
            fs::remove(target, ignored);
        }
    } else {
        fs::create_hard_link(staged, target, publishError);
        if (!publishError) return true;
        if (EntryExists(target)) return false;
    }
    const auto error = publishError.value();
#endif
    throw std::runtime_error("Could not add asset " + ProjectPathText(target) + " (error " + std::to_string(error) + ").");
}
} // namespace detail

// Copy a file into the active project. A GLB that uses sidecars owns a folder
// with the model and its local image/buffer dependencies in their original layout.
inline fs::path ImportFile(const fs::path& source, const fs::path& assetRoot, const fs::path& destinationDirectory) {
    const auto root = fs::canonical(assetRoot);
    const auto destination = fs::canonical(destinationDirectory);
    if (!fs::is_directory(root) || !fs::is_directory(destination) || !detail::Within(destination, root))
        throw std::runtime_error("The import destination must be a folder inside the project's Assets.");
    const auto file = fs::absolute(source).lexically_normal();
    if (!fs::is_regular_file(file))
        throw std::runtime_error("Select an existing file to import: " + ProjectPathText(file));
    const auto sourceDirectory = fs::canonical(file.parent_path());
    const bool alreadyInDestination = sourceDirectory == destination && !fs::is_symlink(file);

    std::map<fs::path, fs::path> dependencies;
    auto extension = ProjectPathText(file.extension());
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    if (extension == ".glb") {
        const auto& dependencyRoot = alreadyInDestination ? root : sourceDirectory;
        scene_document_detail::VisitModelDependencies(file, dependencyRoot, ProjectPathText(file.filename()),
            [&](const fs::path& relative, const fs::path& resolved) {
                if (alreadyInDestination) return;
                for (const auto& component : relative) if (component == "..")
                    throw std::runtime_error("GLB dependencies must be relative files in the model's folder or its subfolders: " + ProjectPathText(relative));
                dependencies.emplace(relative.lexically_normal(), resolved);
            });
    }
    if (alreadyInDestination) return destination / file.filename();

    const bool bundle = !dependencies.empty();
    const auto staging = detail::CreateStaging(destination);
    const detail::StagingCleanup cleanup{staging};
    const auto payload = staging / "asset";
    for (const auto& [relative, resolved] : dependencies) detail::StageFile(resolved, payload / relative);
    detail::StageFile(file, bundle ? payload / file.filename() : payload);

    for (int suffix = 0; suffix < 10000; ++suffix) {
        auto name = file.stem();
        if (suffix) name += " (" + std::to_string(suffix) + ")";
        if (!bundle) name += file.extension();
        const auto target = destination / name;
        if (detail::Publish(payload, target)) return bundle ? target / file.filename() : target;
    }
    throw std::runtime_error("Could not find a free name for " + ProjectPathText(file.filename()));
}
} // namespace engine::asset_import
