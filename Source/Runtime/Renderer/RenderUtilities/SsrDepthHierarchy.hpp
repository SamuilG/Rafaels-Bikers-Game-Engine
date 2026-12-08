#pragma once

#include "setup.hpp"
#include <array>

namespace engine {
class FrameGraphCapture;

class SsrDepthHierarchy {
public:
    static constexpr uint32_t kLevelCount = 4;
    static constexpr uint32_t kBaseTileSize = 4;

    void Configure(const labut2::VulkanContext&, const labut2::Allocator&, ImageAndView depth, VkExtent2D extent);
    void Record(VkCommandBuffer, FrameGraphCapture&) const;
    void MarkSampled(FrameGraphCapture&) const;
    VkImageView View() const { return mRanges.view; }
    VkSampler Sampler() const { return mSampler.handle; }

private:
    ImageAndView mDepth{};
    VkExtent2D mNativeExtent{}, mExtent{};
    labut2::ImageWithView mRanges;
    std::array<labut2::ImageView, kLevelCount> mLevels;
    labut2::Sampler mSampler;
    labut2::DescriptorSetLayout mSetLayout;
    labut2::PipelineLayout mLayout;
    labut2::Pipeline mReduce;
    labut2::DescriptorPool mPool;
    std::array<VkDescriptorSet, kLevelCount> mSets{};
};
}
