#pragma once

#include "Hlod.hpp"
#include "model_loader/engine_model.hpp"

namespace engine {

// Increment when partitioning or simplification changes the generated result.
inline constexpr uint32_t kHlodBuildVersion = 1;
inline constexpr size_t kHlodGeometryBudget = 400ull * 1024 * 1024;

// Build immutable proxy meshes in asset space. Parts outside the returned
// tree continue to use their original mesh at every distance.
HlodData BuildHlod(const EngineModel& model, std::vector<EngineMesh>& proxies,
    void (*poll)() = nullptr);

} // namespace engine
