#pragma once

#include "Hlod.hpp"
#include "model_loader/engine_model.hpp"
#include <memory>
#include <string>

namespace engine {

struct SkeletonAsset;

// Immutable geometry/materials are shared by instances and editor/play worlds.
// Texture pixels are discarded after upload; dimensions remain for diagnostics.
struct ModelAsset {
    std::string key;
    EngineModel model;
    std::shared_ptr<const SkeletonAsset> skeleton;
    uint32_t firstTexture = 0;
    uint32_t firstMaterial = 0;
    uint32_t firstMesh = 0;
    uint64_t gpuBytes = 0;

    // Built once on static import. Proxy meshes have their own renderer slots
    // and never change the source indices used by scene entities or physics.
    HlodData hlod;
    uint32_t firstProxyMesh = 0;
    uint32_t proxyMeshCount = 0;
    uint64_t proxyGpuBytes = 0; // included in gpuBytes
};

// Flecs owns this reference with the mesh entity, including direct destruction
// and world shutdown. The renderer retires GPU objects after the last lease.
struct ModelAssetReference {
    std::shared_ptr<const ModelAsset> asset;
};

} // namespace engine
