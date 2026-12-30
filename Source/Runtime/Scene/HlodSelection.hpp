#pragma once

#include "RenderBatch.hpp"
#include <memory>
#include <span>
#include <vector>

namespace engine {
struct ModelAsset;

// Indexed by this frame's candidate order. All views and their shadows share
// one substitution. Editing, physics and picking keep source IDs.
struct HlodFrame {
    std::vector<uint8_t> replaced;
    std::vector<RenderBatch> proxies;
    uint32_t cells = 0;
    uint32_t parts = 0;
    // Changes whenever proxy placement or substitution membership is rebuilt.
    uint64_t generation = 0;
};

class HlodSelection {
public:
    void Add(const std::shared_ptr<const ModelAsset>& asset, const glm::mat4& transform,
        std::vector<uint64_t> entities);
    template<class Alive> void Prune(Alive alive) {
        if (std::erase_if(mInstances, [&](const auto& instance) {
            for (const auto id : instance.entities) if (alive(id)) return false;
            return true;
        })) mRevision = 0;
    }
    // A nonzero revision is only supplied for the scene's tracked snapshot.
    // Caller-owned spans (including editor previews) always revalidate.
    const HlodFrame* Select(std::span<const RenderBatch> candidates, glm::vec3 eye,
        float focalPixels, float pixelError, std::span<const glm::vec3> portalEyes = {},
        uint64_t sourceRevision = 0, bool preserveEmitters = false);

private:
    struct Instance {
        std::weak_ptr<const ModelAsset> asset;
        glm::mat4 transform;
        std::vector<uint64_t> entities;
        std::vector<uint8_t> active;
        std::vector<int8_t> eligible;
        std::vector<RenderBounds> bounds;
    };
    std::vector<Instance> mInstances;
    std::vector<uint32_t> mLookup;
    uint64_t mRevision = 0;
    bool mPreserveEmitters = false;
    struct Selection {
        size_t instance;
        uint32_t cell;
        bool operator==(const Selection&) const = default;
    };
    std::vector<Selection> mSelected, mPrevious;
    HlodFrame mFrame;
};
} // namespace engine
