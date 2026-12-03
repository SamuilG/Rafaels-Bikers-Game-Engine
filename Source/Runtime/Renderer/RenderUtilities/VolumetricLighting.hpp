#pragma once

#include "setup.hpp"

namespace engine {
class FrameGraph;
struct VolumetricLightingSettings;

class VolumetricLighting {
public:
    static bool HasLights(const glsl::SceneUniform&);
    bool NeedsConfigure(VkImageView depth) const;
    // Reconfigure only when the previous frame resources are idle.
    void Configure(const labut2::VulkanWindow&, const labut2::Allocator&, VkDescriptorSetLayout sceneLayout,
        VkExtent2D, const ImageAndView& sceneColor, const ImageAndView& sceneDepth);

    // The native HDR color is a color attachment and HDR scratch has completed
    // its prior transfer-source use. Restore both layouts and the input depth layout.
    void Record(VkCommandBuffer, VkDescriptorSet sceneSet, const glsl::SceneUniform&,
        const VolumetricLightingSettings&, const ImageAndView& hdrScratch, VkImage shadowMap,
        VkImageLayout depthLayout, bool editorBackdrop, FrameGraph*) const;
    void Shutdown();

private:
    labut2::DescriptorSetLayout mSetLayout;
    labut2::PipelineLayout mLayout;
    labut2::Pipeline mIntegrate, mComposite;
    labut2::Sampler mSampler;
    labut2::DescriptorPool mPool;
    VkDescriptorSet mSet{};
    labut2::ImageWithView mScattering;
    ImageAndView mSceneColor{}, mSceneDepth{};
    VkExtent2D mExtent{}, mHalfExtent{};
};
}
