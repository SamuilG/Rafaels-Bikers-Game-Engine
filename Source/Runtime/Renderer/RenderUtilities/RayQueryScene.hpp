#pragma once

#include "RayQueryCutouts.hpp"
#include "RayQueryGeometry.hpp"
#include "../../Scene/RenderBatch.hpp"
#include "../../Scene/LocalShadowExclusion.hpp"
#include "../../UserState/RayQuerySettings.hpp"
#include <glm/glm.hpp>
#include <memory>
#include <span>

namespace labut2 { class VulkanWindow; class Allocator; }
struct EngineMaterial;

namespace engine {
class FrameGraph;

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
        bool reflectionAttributes{}; // Normals and pose deltas are only sampled by reflections.
    };

    // Call after waiting on this slot's fence, even if the debug view was just disabled.
    bool Prepare(const labut2::VulkanWindow&, const labut2::Allocator&, std::size_t slot,
        std::size_t frameCount, std::span<const RayQueryGeometry>, std::span<const RenderBatch>,
        std::span<const EngineMaterial>, VkExtent2D, RayQueryView, const glm::mat4& viewProjection, glm::vec3 eye, RayQueryStatistics&,
        bool forLighting, const RigidBatchChanges&, std::uint64_t geometryRevision, const Skins&,
        bool alphaTest, std::span<const RayAlphaSource> alphaMaps, LocalShadowExclusion exclusion = {});
    struct Inputs {
        VkAccelerationStructureKHR world;
        VkBuffer meshes;
        // Same order as instanceCustomIndex. Valid during frame preparation only.
        std::span<const RenderBatch* const> batches;
        std::span<const RenderBatch* const> moved;
        bool layoutChanged, materialsChanged;
        std::uint32_t skinnedCount{};
        // Bits refer to the consecutive animated suffix (at most 64 draws).
        std::uint64_t changedPoses{}, skinCasters{};
        std::span<const glm::mat4> bones;
        VkDeviceAddress cutouts{};
        bool rigidCutoutsChanged{};
        // The low seven instance bits index a conservative motion hint.
        // Hash collisions can only cause additional history rejection.
        glm::uvec4 movedRigidHits{};
    };
    Inputs LightingInputs() const;
    Inputs SurfaceInputs() const; // Rigid prefix followed by the admitted animated draws.
    bool DebugView() const;
    void RecordBuild(VkCommandBuffer, FrameGraph*);
    void Record(VkCommandBuffer, VkImage, VkImageView, FrameGraph*);

private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

} // namespace engine
