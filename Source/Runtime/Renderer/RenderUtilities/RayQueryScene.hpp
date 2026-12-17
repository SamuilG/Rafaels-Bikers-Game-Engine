#pragma once

#include "RayQueryGeometry.hpp"
#include "../../UserState/RayQuerySettings.hpp"
#include <glm/glm.hpp>
#include <memory>
#include <span>

namespace labut2 { class VulkanWindow; class Allocator; }
struct RenderBatch;

namespace engine {
class FrameGraph;
struct RigidBatchChanges;

class RayQueryScene {
public:
    RayQueryScene();
    ~RayQueryScene();
    void Shutdown();
    void Invalidate();

    // Call after waiting on this slot's fence, even if the debug view was just disabled.
    bool Prepare(const labut2::VulkanWindow&, const labut2::Allocator&, std::size_t slot,
        std::size_t frameCount, std::span<const RayQueryGeometry>, std::span<const RenderBatch>,
        VkExtent2D, RayQueryView, const glm::mat4& viewProjection, glm::vec3 eye, RayQueryStatistics&,
        bool forLighting, const RigidBatchChanges&, std::uint64_t geometryRevision);
    struct Inputs {
        VkAccelerationStructureKHR world;
        VkBuffer meshes;
        // Same order as instanceCustomIndex. Valid during frame preparation only.
        std::span<const RenderBatch* const> batches;
        std::span<const RenderBatch* const> moved;
        bool layoutChanged, materialsChanged;
    };
    Inputs LightingInputs() const;
    bool DebugView() const;
    void RecordBuild(VkCommandBuffer, FrameGraph*);
    void Record(VkCommandBuffer, VkImage, VkImageView, FrameGraph*);

private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

} // namespace engine
