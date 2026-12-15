#pragma once

#include "HlodBuilder.hpp"
#include <filesystem>

namespace engine {

enum class HlodCacheStatus { Bypassed, Stored, Hit };

// Only file-backed static imports use the disk cache. The returned meshes
// always have asset-local material slots, ready for the normal GPU upload.
HlodData LoadOrBuildHlod(const EngineModel& model, std::vector<EngineMesh>& proxies,
    const std::filesystem::path& source, const std::filesystem::path& directory,
    HlodCacheStatus& status, void (*poll)() = nullptr);

} // namespace engine
