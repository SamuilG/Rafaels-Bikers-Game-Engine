#pragma once
#include "RayReflections.hpp"
#include "../../UserState/RenderSettings.hpp"
#include <filesystem>

namespace engine {
// Progressive renderer. Both history images are shared across
// in-flight submissions on the graphics queue, ordered by explicit barriers.
class PathTracer {
public:
    PathTracer();
    ~PathTracer();
    void Shutdown();
    void Invalidate();
    void ResetHistory();
    bool RequestReference(const std::filesystem::path&, const PathTracingSettings&, PathTracingStatus&);
    void CancelReference(PathTracingStatus&);
    void Submitted(const labut2::VulkanWindow&, const labut2::Allocator&, PathTracingStatus&);
    bool Prepare(const labut2::VulkanWindow&, const labut2::Allocator&, size_t slot, size_t frameCount,
        const RayQueryScene*, const RenderSettings&, VkDescriptorSetLayout sceneLayout,
        VkDescriptorSetLayout skyLayout, VkExtent2D,
        const RayReflections::Inputs&, std::span<const RayQueryGeometry>, const EngineModel&,
        std::span<const DdgiTexture>, PathTracingStatus&);
    void Record(VkCommandBuffer, VkDescriptorSet, const glsl::SceneUniform&, ImageAndView color,
        ImageAndView coverage, ImageAndView depth, VkDescriptorSet sky, float backgroundGain, FrameGraphCapture&);
private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
    std::filesystem::path mExportPath;
    int mExportBounces{}, mExportView{};
    PathTracingMode mExportMode = PathTracingMode::Reference;
    void SaveReference(const labut2::VulkanWindow&, const labut2::Allocator&) const;
};
} // namespace engine
