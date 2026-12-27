#pragma once

#include "setup.hpp"
#include "RayQueryScene.hpp"
#include "DdgiMaterial.hpp"
#include "../../UserState/ReflectionSettings.hpp"
#include <array>

namespace engine {
class FrameGraphCapture;
class DdgiRenderer;

// Produces the same signed HDR correction as deferred SSR.
class RayReflections {
public:
    struct Inputs {
        ImageAndView depth, normal, albedo, emission, material;
        const DdgiRenderer* ddgi{};
        std::span<const labut2::ImageView> textures;
        VkSampler textureSampler{};
        VkImageView dummyTexture{};
    };
    RayReflections();
    ~RayReflections();
    void Invalidate();
    void ResetHistory();
    void Submitted();
    void Shutdown();
    bool Prepare(const labut2::VulkanWindow&, const labut2::Allocator&, size_t slot, size_t frameCount,
        const RayQueryScene*, const ReflectionSettings&, VkDescriptorSetLayout sceneLayout, VkExtent2D,
        Inputs, std::span<const RayQueryGeometry>, const EngineModel&, std::span<const DdgiTexture>,
        ReflectionStatus&);
    bool Hybrid() const;
    bool UsesMotion() const;
    std::array<float, 6> ScreenParameters() const;
    bool Diagnostic() const;
    ImageAndView ScreenTarget(FrameGraphCapture&) const;
    void Record(VkCommandBuffer, VkDescriptorSet scene, const glm::mat4& viewProjection, glm::vec3 eye,
        const ImageAndView& motion, const ImageAndView& output, FrameGraphCapture&) const;
private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};
} // namespace engine
