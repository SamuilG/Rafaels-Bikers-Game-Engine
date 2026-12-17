#pragma once

#include <algorithm>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace engine {

inline bool IsSkyboxImage(const std::filesystem::path& path) {
    auto ext = path.extension().generic_u8string();
    for (auto& ch : ext) if (ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
    return ext == u8".hdr" || ext == u8".png" || ext == u8".jpg" || ext == u8".jpeg";
}

// Authored sky paths are relative to the project's Assets directory. Check
// the portable spelling even when reading a scene without a mounted project.
inline void ValidateSkyboxAsset(const std::string& asset) {
    namespace fs = std::filesystem;
    if (asset.empty() || asset.size() > 1024 || asset.find_first_of("\\:") != std::string::npos ||
        asset.find("//") != std::string::npos ||
        std::any_of(asset.begin(), asset.end(), [](unsigned char c) { return c < 32 || c == 127; }))
        throw std::runtime_error("Invalid skybox asset path. Use a path relative to Assets with '/' separators.");
    const auto path = fs::u8path(asset);
    if (path.has_root_path() || *path.begin() == "Assets")
        throw std::runtime_error("Skybox paths must be relative to Assets, e.g. Skybox/Day.hdr.");
    for (const auto& part : path)
        if (part.empty() || part == ".." || part == "." || part.native().back() == ' ' || part.native().back() == '.')
            throw std::runtime_error("Invalid skybox path component in " + asset);
    if (!IsSkyboxImage(path))
        throw std::runtime_error("Expected a .hdr, .png, .jpg or .jpeg skybox image.");
}

inline std::filesystem::path ResolveSkyboxAsset(const std::filesystem::path& assets, const std::string& asset) {
    namespace fs = std::filesystem;
    ValidateSkyboxAsset(asset);
    const auto root = fs::canonical(assets);
    const auto file = fs::weakly_canonical(root / fs::u8path(asset));
    const auto relative = file.lexically_relative(root);
    if (relative.empty() || relative.is_absolute() || *relative.begin() == "..")
        throw std::runtime_error("Skybox path escapes Assets: " + asset);
    if (!fs::is_regular_file(file) || fs::file_size(file) == 0)
        throw std::runtime_error("Skybox image is missing or empty: " + asset);
    return file;
}

} // namespace engine
