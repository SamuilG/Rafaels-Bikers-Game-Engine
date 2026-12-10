#pragma once

#include "setup.hpp"
#include <array>

namespace engine {
class FrameGraph;
class FrameGraphCapture;
struct BloomSettings;

struct BloomTemporalFrame {
    glm::vec2 jitterPixels;
    float nearPlane, farPlane;
    bool historyValid;
};

class Bloom {
public:
    // Reconfigure when previous frames are idle. sourceExtent is the size of hdr.
    void Configure(const labut2::VulkanWindow&, const labut2::Allocator&, VkExtent2D sourceExtent,
        const ImageAndView& hdr, const ImageAndView& metadata, const ImageAndView& ssr, const ImageAndView& ssao,
        ImageAndView temporalDepth = {}, ImageAndView temporalMotion = {});
    ImageAndView Output() const;
    void Record(VkCommandBuffer, const BloomSettings&, bool editorBackdrop, bool applyScreenEffects, FrameGraph*,
        const BloomTemporalFrame* temporal = nullptr);
    void ResetHistory();
    void Shutdown();

private:
    static constexpr std::size_t kMaxLevels = 5;
    struct Level {
        VkExtent2D extent{};
        labut2::ImageWithView down;
        labut2::ImageWithView up;
        VkDescriptorSet downSet{};
        VkDescriptorSet upSet{};
    };
    struct History {
        labut2::ImageWithView target;
        VkDescriptorSet resolveSet{};
        VkDescriptorSet downSet{};
        VkDescriptorSet upSet{};
    };
    const History& RecordTemporal(VkCommandBuffer, const BloomTemporalFrame&, float bloomThreshold, FrameGraphCapture&);

    labut2::DescriptorSetLayout mSetLayout, mTemporalSetLayout;
    labut2::PipelineLayout mLayout, mTemporalLayout;
    labut2::Pipeline mPrefilter, mDownsample, mUpsample, mTemporalResolve;
    labut2::Sampler mSampler, mTemporalSampler;
    labut2::DescriptorPool mPool;
    std::array<Level, kMaxLevels> mLevels{};
    std::size_t mLevelCount = 0;
    std::array<ImageAndView, 4> mInputs{};
    std::array<History, 2> mHistory{};
    ImageAndView mTemporalDepth{}, mTemporalMotion{};
    glm::vec2 mPreviousJitter{};
    std::size_t mNextHistory = 0;
    bool mTemporalLayoutsReady = false;
    bool mHistoryValid = false;
};
}
