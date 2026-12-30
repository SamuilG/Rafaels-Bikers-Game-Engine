#pragma once
#include "setup.hpp"
#include "../FrameGraph.hpp"
#include <array>

namespace engine {
struct ScreenSpaceGiFrame;
class DdgiRenderer;
class StaticEmitterRenderer;
class FrameGraphCapture;
// Shared single-sample HDR composition. Portal views remain Forward, while the
// main Deferred view applies screen-space effects before transparent surfaces.
class SceneComposition {
public:
    using Views = std::array<ImageAndView, 5>; // Main, Portal A, A scratch, B, B scratch.
    bool NeedsConfigure(VkExtent2D extent, VkImageView mainColor, bool hdr) const;
    void Configure(const labut2::VulkanWindow&, const labut2::Allocator&, VkDescriptorSetLayout scene,
        VkDescriptorSetLayout material, VkDescriptorSetLayout bones, VkImageView fallback,
        const Views& colors, const Views& sceneMasks,
        const ImageAndView& ssr, const ImageAndView& ssao, bool hdr, VkExtent2D extent = {});
    VkDescriptorSet CreatePortalViewSet(const labut2::VulkanWindow&, VkDescriptorPool,
        const ImageAndView& color, const ImageAndView& sceneMask) const;
    void SetPortalView(uint32_t view, const ImageAndView& color, const ImageAndView& sceneMask, VkDescriptorSet set);
    void Shutdown();
    // Compose and Finish bracket the optional screen trace. Publish exposes the
    // GI-lit scratch as an immutable source until AddReflections resumes writes.
    void ComposeLighting(VkCommandBuffer, bool editorBackdrop, FrameGraph*, const ScreenSpaceGiFrame*, DdgiRenderer*,
        StaticEmitterRenderer*, const glm::mat4&);
    void PublishLighting(VkCommandBuffer);
    void AddReflections(VkCommandBuffer, bool editorBackdrop, FrameGraph*);
    void FinishHdrEffects(VkCommandBuffer, FrameGraph*);
    void SeedReactive(VkCommandBuffer, uint32_t view, bool forceReactive, FrameGraph*, VkExtent2D viewport = {});
    void BeginTransparency(VkCommandBuffer, uint32_t view, const ImageAndView& depth, FrameGraphCapture&,
        VkExtent2D viewport, bool refractive, bool composed);
    VkPipelineLayout TransparencyLayout() const { return mTransparencyLayout.handle; }
    VkPipeline RigidPipeline() const { return mRigid.handle; }
    VkPipeline SkinnedPipeline() const { return mSkinned.handle; }
    ImageAndView HdrScratch() const { return {mHdrScratch.image, mHdrScratch.view}; }
    const labut2::ImageWithView& Reactive(uint32_t view) const { return mReactive[MaskIndex(view)]; }
    static uint32_t MaskIndex(uint32_t view) { return (view + 1) / 2; }
private:
    VkDescriptorSet BackgroundSet(VkImageView view) const;
    void WriteViewSet(VkDevice, VkDescriptorSet, const ImageAndView& color, const ImageAndView& sceneMask,
        bool beforeReflections = false) const;
    void Fullscreen(VkCommandBuffer, uint32_t view, VkPipeline, const ImageAndView& output,
        VkAttachmentLoadOp load, float parameter, VkExtent2D viewport = {});
    Views mColors{}, mSceneMasks{};
    ImageAndView mSsr{}, mSsao{};
    // The renderer owns the device and allocator until after Shutdown().
    const labut2::VulkanWindow* mWindow = nullptr;
    const labut2::Allocator* mAllocator = nullptr;
    labut2::ImageWithView mHdrScratch, mHalfBackground;
    std::array<labut2::ImageWithView, 3> mReactive;
    labut2::DescriptorSetLayout mSetLayout, mBackgroundLayout;
    labut2::PipelineLayout mLayout, mTransparencyLayout;
    labut2::Pipeline mHdrEffects, mReflectionAdd, mSeed, mRigid, mSkinned;
    labut2::DescriptorPool mPool;
    labut2::Sampler mSampler, mBackgroundSampler;
    VkDescriptorSet mFallbackSet{}, mFullSet{}, mHalfSet{};
    static constexpr uint32_t kBeforeReflections = 5;
    std::array<VkDescriptorSet, kBeforeReflections + 1> mSets{};
    VkExtent2D mExtent{};
};
}
