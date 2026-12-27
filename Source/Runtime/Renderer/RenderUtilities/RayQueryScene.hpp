#pragma once

#include "RayQueryGeometry.hpp"
#include "../../UserState/RayQuerySettings.hpp"
#include <glm/glm.hpp>
#include <memory>
#include <span>

namespace labut2 { class VulkanWindow; class Allocator; }
struct RenderBatch;
struct EngineMaterial;

namespace engine {
class FrameGraph;
struct RigidBatchChanges;

class RayQueryScene {
public:
    RayQueryScene();
    ~RayQueryScene();
    void Shutdown();
    void Invalidate();

    struct Skins {
        std::span<const RenderBatch> draws;
        std::span<const glm::mat4> bones;
        VkDeviceAddress palette{};
        std::uint64_t player{};
        std::uint32_t budget{};
        bool refitTlas{};
    };

    // Call after waiting on this slot's fence, even if the debug view was just disabled.
    bool Prepare(const labut2::VulkanWindow&, const labut2::Allocator&, std::size_t slot,
        std::size_t frameCount, std::span<const RayQueryGeometry>, std::span<const RenderBatch>,
        std::span<const EngineMaterial>, VkExtent2D, RayQueryView, const glm::mat4& viewProjection, glm::vec3 eye, RayQueryStatistics&,
        bool forLighting, const RigidBatchChanges&, std::uint64_t geometryRevision, const Skins&);
    struct Inputs {
        VkAccelerationStructureKHR world;
        VkBuffer meshes;
        // Same order as instanceCustomIndex. Valid during frame preparation only.
        std::span<const RenderBatch* const> batches;
        std::span<const RenderBatch* const> moved;
        bool layoutChanged, materialsChanged;
        std::uint32_t skinnedCount{};
    };
    Inputs LightingInputs() const;
    Inputs ReflectionInputs() const;
    bool DebugView() const;
    void RecordBuild(VkCommandBuffer, FrameGraph*);
    void Record(VkCommandBuffer, VkImage, VkImageView, FrameGraph*);

private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

} // namespace engine
