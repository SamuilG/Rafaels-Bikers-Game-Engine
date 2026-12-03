#pragma once

#include "setup.hpp"
#include <array>

namespace engine {
class FrameGraph;
struct BloomSettings;

class Bloom {
public:
    // Reconfigure when previous frames are idle. sourceExtent is the size of hdr.
    void Configure(const labut2::VulkanWindow&, const labut2::Allocator&, VkExtent2D sourceExtent,
        const ImageAndView& hdr, const ImageAndView& metadata, const ImageAndView& ssr, const ImageAndView& ssao);
    ImageAndView Output() const;
    void Record(VkCommandBuffer, const BloomSettings&, bool editorBackdrop, bool applyScreenEffects, FrameGraph*);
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

    labut2::DescriptorSetLayout mSetLayout;
    labut2::PipelineLayout mLayout;
    labut2::Pipeline mPrefilter, mDownsample, mUpsample;
    labut2::Sampler mSampler;
    labut2::DescriptorPool mPool;
    std::array<Level, kMaxLevels> mLevels{};
    std::size_t mLevelCount = 0;
    std::array<ImageAndView, 4> mInputs{};
};
}
