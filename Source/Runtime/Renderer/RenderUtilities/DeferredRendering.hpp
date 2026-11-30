#pragma once
#include "setup.hpp"
#include "../FrameGraph.hpp"
#include <array>

namespace engine {
// Only main-view opaque shading is deferred. Normal/depth and the two HDR
// outputs keep the existing contracts with forward surfaces and post effects.
class DeferredRendering {
public:
    bool NeedsConfigure(VkExtent2D extent, VkImageView normal, VkImageView depth) const;
    void Configure(const labut2::VulkanWindow&, const labut2::Allocator&, VkPipelineLayout geometryLayout,
        VkPipelineLayout skinnedLayout, VkDescriptorSetLayout sceneLayout, VkImageView normal, VkImageView depth);
    void Shutdown(); // Device work has completed.
    void BeginGeometry(VkCommandBuffer, const ImageAndView& normal, const ImageAndView& depth, FrameGraph*);
    void Light(VkCommandBuffer, const glsl::SceneUniform&, VkDescriptorSet scene, const ImageAndView& color,
        const ImageAndView& bright, const ImageAndView& normal, const ImageAndView& depth,
        VkImage shadow, VkClearColorValue clearColor, FrameGraph*);
    VkPipeline GeometryPipeline() const { return mGeometry.handle; }
    VkPipeline SkinnedPipeline() const { return mSkinned.handle; }
    VkPipeline CheckpointPipeline() const { return mCheckpoint.handle; }
private:
    std::array<labut2::ImageWithView, 3> mImages; // Albedo/alpha, emissive/metallic, material AO.
    labut2::DescriptorSetLayout mSetLayout;
    labut2::PipelineLayout mLightLayout;
    labut2::Pipeline mGeometry, mSkinned, mCheckpoint, mLighting;
    labut2::DescriptorPool mPool;
    labut2::Sampler mSampler;
    VkDescriptorSet mSet = VK_NULL_HANDLE;
    VkExtent2D mExtent{};
    VkImageView mNormal = VK_NULL_HANDLE, mDepth = VK_NULL_HANDLE;
};
}
