#pragma once

#include "setup.hpp"
#include "RayQueryScene.hpp"
#include "DdgiMaterial.hpp"
#include "../../UserState/ReflectionSettings.hpp"

namespace engine {
class FrameGraphCapture;
class DdgiRenderer;

// Produces the same signed HDR correction as deferred SSR.
class RayReflections {
public:
    struct Inputs {
        ImageAndView depth, normal, albedo, emission, material;
        const DdgiRenderer* ddgi{};
    };
    RayReflections();
    ~RayReflections();
    void Invalidate();
    void Shutdown();
    bool Prepare(const labut2::VulkanWindow&, const labut2::Allocator&, size_t slot, size_t frameCount,
        const RayQueryScene*, const ReflectionSettings&, VkDescriptorSetLayout sceneLayout, VkExtent2D,
        Inputs, std::span<const RayQueryGeometry>, const EngineModel&, std::span<const DdgiTexture>,
        ReflectionStatus&);
    bool Hybrid() const;
    bool Diagnostic() const;
    ImageAndView ScreenTarget(FrameGraphCapture&) const;
    void Record(VkCommandBuffer, VkDescriptorSet scene, const glm::mat4& viewProjection,
        const ImageAndView& output, FrameGraphCapture&) const;
private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};
} // namespace engine
