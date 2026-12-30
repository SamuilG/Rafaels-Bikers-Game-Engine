#pragma once

#include "setup.hpp"
#include "DdgiMaterial.hpp"
#include "RayQueryScene.hpp"
#include "../../UserState/DdgiSettings.hpp"
#include <memory>

namespace engine {
class FrameGraph;
struct RenderSettings;

// Borrowed for one submitted frame. The emitter pass owns the immutable
// material/index buffers until this flight slot's fence is signalled.
struct EmitterTable {
    VkBuffer materials{}, texels{};
    bool changed{};
    glm::vec4 emitterModel{}; // Range squared, directionality, area scale, gain. Zero range means legacy.
    explicit operator bool() const { return materials != VK_NULL_HANDLE; }
};

// A fixed world-space grid and an optional finer scrolling grid share one atlas and ray budget.
class DdgiRenderer {
public:
    struct Inputs {
        ImageAndView depth, normal, mask, albedo, emission, scene, ao, material;
        VkImageView irradiance, skybox;
        VkSampler environmentSampler;
        AtmosphereData skySnapshot{}; // Published cube, which can lag the live sun.
        glm::vec3 nearFocus{}; // Stable world anchor for automatic large-scene coverage.
        // RTGI retains both buffers in its matching flight slot until the
        // fence signals. Cache mode never owns or composites a second table.
        VkBuffer hitMaterials{}, hitTexels{};
        EmitterTable emitters{};
        bool CacheOnly() const { return hitMaterials != VK_NULL_HANDLE; }
    };
    DdgiRenderer();
    ~DdgiRenderer();
    void Invalidate();
    void Shutdown();
    bool Prepare(const labut2::VulkanWindow&, const labut2::Allocator&, std::size_t slot, std::size_t frameCount,
        const RayQueryScene*, const RayQueryStatistics&, const DdgiSettings&, std::uint32_t resetSequence,
        const glsl::SceneUniform&, VkExtent2D, const Inputs&, std::span<const RayQueryGeometry>,
        const EngineModel&, std::span<const DdgiTexture>, DdgiStatus&);
    bool IndirectOnly() const;
    bool HistoryReset() const;
    // Counts the distributed walk only. Local priority visits do not advance it.
    float FixedSweepProgress() const;
    std::uint32_t CacheRelightSweeps() const;
    // A read-only view of this slot's published atlas, grid and placement data.
    std::array<VkDescriptorBufferInfo, 3> ReflectionProbes() const;
    void RecordProbes(VkCommandBuffer, const glm::mat4& viewProjection, FrameGraph*);
    void RecordComposite(VkCommandBuffer, const ImageAndView& output, bool backdrop, FrameGraph*);
private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};
// Direct light on visible receivers. No probe placement, atlas or GI
// selection is required. Shares sampling kernels with the integrated path.
class StaticEmitterRenderer {
public:
    StaticEmitterRenderer();
    ~StaticEmitterRenderer();
    void Invalidate();
    void Shutdown();
    bool Prepare(const labut2::VulkanWindow&, const labut2::Allocator&, std::size_t slot, std::size_t frames,
        const RayQueryScene*, const RenderSettings&, std::uint32_t localShadowMask, bool includeMaps,
        std::uint32_t reset, const glsl::SceneUniform&, VkExtent2D, const DdgiRenderer::Inputs&,
        std::span<const RayQueryGeometry>, const EngineModel&, std::span<const DdgiTexture>, DdgiStatus&);
    bool Indexed(std::uint64_t entityId) const;
    EmitterTable Table() const;
    bool Only() const;
    bool Enabled() const;
    std::uint32_t SampledDiffuseMask() const;
    void CancelLocalVisibility(const labut2::Allocator&, bool emitterOnly);
    void Record(VkCommandBuffer, const glm::mat4& viewProjection, const ImageAndView& output, bool backdrop, FrameGraph*,
        bool source = false);
private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

} // namespace engine
