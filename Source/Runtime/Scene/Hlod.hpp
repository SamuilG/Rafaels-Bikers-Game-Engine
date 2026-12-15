#pragma once

#include "../Renderer/RenderUtilities/frustum.hpp"
#include <cstdint>
#include <vector>

namespace engine {

// All indices in the immutable tree are asset-local. A part is an entry in
// EngineModel::scenes, not a mesh ID (many parts can reference one mesh).
struct HlodProxy {
    uint32_t meshIndex;
    uint32_t materialIndex;
    RenderBounds bounds;
};

struct HlodCell {
    RenderBounds bounds;
    float error = 0; // maximum simplification error in asset units
    std::vector<uint32_t> parts;
    std::vector<uint32_t> children;
    std::vector<HlodProxy> proxies;
};

struct HlodData {
    std::vector<HlodCell> cells;
    std::vector<uint32_t> roots;
};

} // namespace engine
