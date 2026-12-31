#pragma once
#include "RayReflections.hpp"
#include "../../UserState/RenderSettings.hpp"

namespace engine {
// Progressive reference renderer. Both history images are shared across
// in-flight submissions on the graphics queue, ordered by explicit barriers.
class PathTracer {
public:
    PathTracer();
    ~PathTracer();
    void Shutdown();
    void Invalidate();
    void ResetHistory();
    void Submitted(PathTracingStatus&);
    bool Prepare(const labut2::VulkanWindow&, const labut2::Allocator&, size_t slot, size_t frameCount,
        const RayQueryScene*, const PathTracingSettings&, VkDescriptorSetLayout, VkExtent2D,
        const RayReflections::Inputs&, std::span<const RayQueryGeometry>, const EngineModel&,
        std::span<const DdgiTexture>, PathTracingStatus&);
    void Record(VkCommandBuffer, VkDescriptorSet, const glsl::SceneUniform&, ImageAndView color,
        ImageAndView coverage, ImageAndView depth, float backgroundGain, FrameGraphCapture&);
private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};
} // namespace engine
