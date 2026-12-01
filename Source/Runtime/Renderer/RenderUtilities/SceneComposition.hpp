#pragma once
#include "setup.hpp"
#include "../FrameGraph.hpp"
#include <array>

namespace engine {
struct ScreenSpaceGiFrame;
// Shared single-sample HDR composition. Portal views remain Forward, while the
// main Deferred view applies screen-space effects before transparent surfaces.
class SceneComposition {
public:
    using Views = std::array<ImageAndView, 5>; // Main, Portal A, A scratch, B, B scratch.
    bool NeedsConfigure(VkExtent2D extent, VkImageView mainColor, bool hdr) const;
    void Configure(const labut2::VulkanWindow&, const labut2::Allocator&, VkPipelineLayout rigid,
        VkPipelineLayout skinned, const Views& colors, const Views& bright,
        const ImageAndView& ssr, const ImageAndView& ssao, bool hdr,
        VkExtent2D extent = {}, ImageAndView upscaled = {});
    void Shutdown();
    void ApplyHdrEffects(VkCommandBuffer, bool editorBackdrop, FrameGraph*, const ScreenSpaceGiFrame* gi = nullptr);
    void SeedReactive(VkCommandBuffer, uint32_t view, bool forceReactive, FrameGraph*);
    void BeginTransparency(VkCommandBuffer, uint32_t view, const ImageAndView& depth, FrameGraph*);
    void ExtractBloom(VkCommandBuffer, FrameGraph*); // HDR color is a sampled image.
    VkPipeline RigidPipeline() const { return mRigid.handle; }
    VkPipeline SkinnedPipeline() const { return mSkinned.handle; }
    const labut2::ImageWithView& Reactive(uint32_t view) const { return mReactive[MaskIndex(view)]; }
    static uint32_t MaskIndex(uint32_t view) { return (view + 1) / 2; }
private:
    void Fullscreen(VkCommandBuffer, uint32_t view, VkPipeline, const ImageAndView& output,
        VkAttachmentLoadOp load, float parameter);
    Views mColors{}, mBright{};
    ImageAndView mSsr{}, mSsao{}, mUpscaled{};
    labut2::ImageWithView mHdrScratch;
    std::array<labut2::ImageWithView, 3> mReactive;
    labut2::DescriptorSetLayout mSetLayout;
    labut2::PipelineLayout mLayout;
    labut2::Pipeline mHdrEffects, mSeed, mBloom, mRigid, mSkinned;
    labut2::DescriptorPool mPool;
    labut2::Sampler mSampler;
    std::array<VkDescriptorSet, 5> mSets{};
    VkExtent2D mExtent{};
};
}
