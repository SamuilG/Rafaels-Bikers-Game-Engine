#pragma once

#include "Runtime/Project/EditorProjectActions.hpp"
#include "Runtime/Project/ProjectStorage.hpp"

namespace engine::apps {

class RecentProjects {
public:
    static constexpr std::size_t Capacity = 10;

    explicit RecentProjects(const std::filesystem::path& settingsPath)
        : mSettingsPath(std::filesystem::absolute(settingsPath).lexically_normal()) {
        Load();
    }

    // Called only after the editor successfully opens a project or binds Save As.
    // An unavailable settings file must never prevent either operation.
    void Record(const std::filesystem::path& path) {
        try {
            const auto canonical = std::filesystem::canonical(path);
            if (mPaths.empty() || !SamePath(mPaths.front(), canonical)) {
                std::erase_if(mPaths, [&](const auto& item) { return SamePath(item, canonical); });
                mPaths.insert(mPaths.begin(), canonical);
                if (mPaths.size() > Capacity) mPaths.pop_back();
                mNeedsSave = true;
            }
            if (mNeedsSave) Save();
        } catch (const std::exception&) {
            // Keep the in-memory list when the settings folder cannot be written.
        }
    }

    // Resolve manifests on demand so renamed scenes and unavailable project
    // paths are reflected without opening any scene documents.
    std::vector<EditorRecentProject> Projects() const {
        std::vector<EditorRecentProject> result;
        result.reserve(mPaths.size());
        for (const auto& path : mPaths) {
            EditorRecentProject item;
            item.path = ProjectPathText(path);
            try {
                auto project = ProjectDescriptor::LoadMetadata(path);
                item.name = std::move(project.name);
                item.startupScene = std::move(project.startupScene);
                for (auto& scene : project.scenes) item.scenes.push_back({std::move(scene.id), std::move(scene.name)});
            } catch (const std::exception& error) {
                item.name = ProjectPathText(path.stem());
                item.error = error.what();
            }
            result.push_back(std::move(item));
        }
        return result;
    }

private:
    static bool SamePath(const std::filesystem::path& a, const std::filesystem::path& b) {
        if (a == b) return true;
#ifdef _WIN32
        // Windows paths are normally case-insensitive. Check the actual files
        // as well, in case their directory has case-sensitive paths enabled.
        if (CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL) {
            std::error_code error;
            return std::filesystem::equivalent(a, b, error);
        }
#endif
        return false;
    }

    void Load() {
        namespace fs = std::filesystem;
        try {
            if (!fs::is_regular_file(mSettingsPath) || fs::file_size(mSettingsPath) > 2 * 1024 * 1024) return;
            std::ifstream input(mSettingsPath, std::ios::binary);
            const auto entries = nlohmann::json::parse(input, nullptr, false);
            if (!entries.is_array()) return;
            for (const auto& entry : entries) {
                if (!entry.is_string()) continue;
                const auto& text = entry.get_ref<const std::string&>();
                if (text.find('\0') != std::string::npos) continue;
                try {
                    const auto path = fs::u8path(text);
                    if (!path.is_absolute()) continue;
                    const auto canonical = fs::weakly_canonical(path);
                    if (std::none_of(mPaths.begin(), mPaths.end(), [&](const auto& item) { return SamePath(item, canonical); }))
                        mPaths.push_back(canonical);
                } catch (const fs::filesystem_error&) {
                    // A single malformed path should not hide the other entries.
                    continue;
                }
                if (mPaths.size() == Capacity) break;
            }
        } catch (const std::exception&) {
            // Missing, unreadable or invalid history is optional editor state.
        }
    }

    void Save() {
        namespace fs = std::filesystem;
        auto entries = nlohmann::json::array();
        for (const auto& path : mPaths) entries.push_back(ProjectPathText(path));

        const auto directory = mSettingsPath.parent_path();
        fs::create_directories(directory);
        static std::atomic<std::uint64_t> sequence{0};
        const auto time = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto staging = directory / (".steer-recent-" + std::to_string(time) + "-" + std::to_string(sequence++));
        if (!fs::create_directory(staging)) return;
        const auto file = staging / "history.json";
        std::error_code ignored;
        try {
            project_storage::WriteJson(file, entries);
            project_storage::ReplaceFile(file, mSettingsPath);
        } catch (...) {
            fs::remove(file, ignored);
            fs::remove(staging, ignored);
            throw;
        }
        fs::remove(staging, ignored);
        mNeedsSave = false;
    }

    std::filesystem::path mSettingsPath;
    std::vector<std::filesystem::path> mPaths;
    bool mNeedsSave = false;
};

} // namespace engine::apps
