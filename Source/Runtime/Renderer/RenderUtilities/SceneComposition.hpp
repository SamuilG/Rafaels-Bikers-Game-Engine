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
        VkPipelineLayout skinned, const Views& colors, const Views& sceneMasks,
        const ImageAndView& ssr, const ImageAndView& ssao, bool hdr, VkExtent2D extent = {});
    VkDescriptorSet CreatePortalViewSet(const labut2::VulkanWindow&, VkDescriptorPool,
        const ImageAndView& color, const ImageAndView& sceneMask) const;
    void SetPortalView(uint32_t view, const ImageAndView& color, const ImageAndView& sceneMask, VkDescriptorSet set);
    void Shutdown();
    void ApplyHdrEffects(VkCommandBuffer, bool editorBackdrop, FrameGraph*, const ScreenSpaceGiFrame* gi = nullptr);
    void SeedReactive(VkCommandBuffer, uint32_t view, bool forceReactive, FrameGraph*, VkExtent2D viewport = {});
    void BeginTransparency(VkCommandBuffer, uint32_t view, const ImageAndView& depth, FrameGraph*, VkExtent2D viewport = {});
    VkPipeline RigidPipeline() const { return mRigid.handle; }
    VkPipeline SkinnedPipeline() const { return mSkinned.handle; }
    ImageAndView HdrScratch() const { return {mHdrScratch.image, mHdrScratch.view}; }
    const labut2::ImageWithView& Reactive(uint32_t view) const { return mReactive[MaskIndex(view)]; }
    static uint32_t MaskIndex(uint32_t view) { return (view + 1) / 2; }
private:
    void WriteViewSet(VkDevice, VkDescriptorSet, const ImageAndView& color, const ImageAndView& sceneMask) const;
    void Fullscreen(VkCommandBuffer, uint32_t view, VkPipeline, const ImageAndView& output,
        VkAttachmentLoadOp load, float parameter, VkExtent2D viewport = {});
    Views mColors{}, mSceneMasks{};
    ImageAndView mSsr{}, mSsao{};
    labut2::ImageWithView mHdrScratch;
    std::array<labut2::ImageWithView, 3> mReactive;
    labut2::DescriptorSetLayout mSetLayout;
    labut2::PipelineLayout mLayout;
    labut2::Pipeline mHdrEffects, mSeed, mRigid, mSkinned;
    labut2::DescriptorPool mPool;
    labut2::Sampler mSampler;
    std::array<VkDescriptorSet, 5> mSets{};
    VkExtent2D mExtent{};
};
}
