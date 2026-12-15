#pragma once

#include "Hlod.hpp"
#include "model_loader/engine_model.hpp"

namespace engine {

// Build immutable proxy meshes in asset space. Parts outside the returned
// tree continue to use their original mesh at every distance.
HlodData BuildHlod(const EngineModel& model, std::vector<EngineMesh>& proxies,
    void (*poll)() = nullptr);

} // namespace engine
