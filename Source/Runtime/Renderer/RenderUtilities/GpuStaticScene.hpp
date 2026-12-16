#pragma once

#include "RigidDrawStream.hpp"
#include "../../Rhi/commands.hpp"
#include "../../Scene/RenderBatch.hpp"
#include "../../Scene/ClusterPagePool.hpp"
#include <optional>

namespace engine {

// Immutable until the scene's static revision changes. An indirect run uses
// the existing material descriptor and page bindings, so no bindless texture
// feature or additional material copy is needed.
struct GpuStaticScene {
    struct Task {
        glm::vec3 center;
        uint32_t firstIndex;
        glm::vec3 halfExtent;
        uint32_t indexCount;
        glm::uvec4 draw; // vertexOffset, source slot, run ID, command base
        uint32_t parent = 0; // absolute task index plus one, zero for a root
        float error = 0;
        uint32_t page = 0; // virtual page plus one, or zero for pinned indices
        uint32_t reserved = 0;
    };
    static_assert(sizeof(Task) == 64 && offsetof(Task, draw) == 32 && offsetof(Task, parent) == 48);
    struct Run {
        uint32_t mesh, material, first, count;
        bool partitioned;
    };
    labut2::Buffer transforms, tasks, partitionIndices;
    std::vector<Run> runs;
    std::optional<ClusterPageSource> pageSource;
    std::optional<ClusterPagePool> pagePool;
    uint64_t indexBytes = 0;
    uint32_t Pages() const { return pagePool ? uint32_t(pagePool->Table().size()) : 0; }
    VkDeviceSize FeedbackBytes() const { return VkDeviceSize(Pages()) * sizeof(uint32_t); }
    // The GPU indexes the original slots. Flecs may reorder live candidates
    // when an entity disappears or changes table, even if its neighbours
    // have not moved. Reconcile those slots only on a scene revision.
    struct Source {
        glm::mat4 transform{};
        uint64_t entity = 0;
        uint32_t mesh{}, material{};
    };
    std::vector<Source> sources;
    std::vector<uint32_t> lookup, live;
    std::vector<uint8_t> resident;
    uint32_t taskCount = 0, leafCount = 0, leafRuns = 0;
    bool layered = false;

    void Remap(std::span<const RenderBatch> candidates, std::span<const uint8_t> staticSlots) {
        resident.assign(candidates.size(), 0);
        live.assign(sources.size(), UINT32_MAX);
        for (uint32_t i = 0; i < candidates.size(); ++i) {
            const auto& b = candidates[i];
            if (!staticSlots[i] || b.materialInstance || !b.entityId) continue;
            const uint32_t key = uint32_t(b.entityId);
            const auto slot = key < lookup.size() ? lookup[key] : i;
            if (slot >= sources.size()) continue;
            const auto& src = sources[slot];
            // Compare the generation as well as the low Flecs index. Newly
            // spawned, moved or edited parts stay in the CPU dynamic stream.
            if (src.entity != b.entityId || src.mesh != b.meshIndex ||
                src.material != b.materialIndex || src.transform != b.transform) continue;
            live[slot] = i;
            resident[i] = 1;
        }
    }

    bool Build(const labut2::VulkanContext& context, const labut2::Allocator& allocator,
        VkCommandPool pool, const RigidGeometry& geometry, std::span<const EngineMaterial> materials,
        std::span<const RenderBatch> candidates, std::span<const uint8_t> staticSlots,
        uint32_t maxDraws, uint32_t maxStorage, uint32_t budgetMiB);
};

} // namespace engine
