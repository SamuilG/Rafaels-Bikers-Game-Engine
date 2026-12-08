#pragma once

#include "setup.hpp"

namespace engine {
class FrameGraph;
struct VolumetricLightingSettings;

class VolumetricLighting {
public:
    struct PortalTarget {
        labut2::ImageWithView scattering;
        VkDescriptorSet set = VK_NULL_HANDLE;
        VkExtent2D extent{};
    };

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
    // Descriptor and scattering image follow the lifetime of the owning portal render target.
    PortalTarget CreatePortalTarget(const labut2::VulkanWindow&, const labut2::Allocator&, VkDescriptorPool,
        VkExtent2D viewport, VkImageView depth);
    void RecordPortal(VkCommandBuffer, VkDescriptorSet sceneSet, const glsl::SceneUniform&,
        const VolumetricLightingSettings&, const PortalTarget&, const ImageAndView& color,
        const ImageAndView& depth, VkExtent2D viewport, VkImage shadowMap, float weight,
        FrameGraph*, const char* viewName) const;
    void Shutdown();

private:
    labut2::DescriptorSetLayout mSetLayout;
    labut2::PipelineLayout mLayout;
    labut2::Pipeline mIntegrate, mComposite, mPortalComposite;
    labut2::Sampler mSampler;
    labut2::DescriptorPool mPool;
    VkDescriptorSet mSet{};
    labut2::ImageWithView mScattering;
    ImageAndView mSceneColor{}, mSceneDepth{};
    VkExtent2D mExtent{}, mHalfExtent{};
};
}
