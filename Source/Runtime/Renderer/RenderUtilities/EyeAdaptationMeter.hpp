#pragma once

#include "setup.hpp"
#include "../../Rhi/vkbuffer.hpp"
#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace engine {
class FrameGraph;

class EyeAdaptationMeter {
public:
    static constexpr VkExtent2D kExtent{96, 54};
    static constexpr float kInvalidSample = -100.0f;

    // Configure or shut down only after queued metering commands are idle.
    void Configure(const labut2::VulkanWindow&, const labut2::Allocator&, std::size_t slots,
        const ImageAndView& hdr, const ImageAndView& metadata, const ImageAndView& ssr, const ImageAndView& ssao);
    void Record(VkCommandBuffer cmd, std::size_t slot, bool editorBackdrop, bool applyScreenEffects, FrameGraph*);
    // The caller waits for the frame slot's existing fence before reading.
    // The returned view is consumed before the slot is submitted again.
    std::span<const float> Read(std::size_t slot);
    void DiscardSamples();
    void Shutdown();

private:
    struct Slot {
        labut2::Buffer readback;
        const float* mapped = nullptr;
        bool pending = false;
    };

    labut2::DescriptorSetLayout mSetLayout;
    labut2::PipelineLayout mLayout;
    labut2::Pipeline mPipeline;
    labut2::Sampler mSampler;
    labut2::DescriptorPool mPool;
    VkDescriptorSet mSet{};
    labut2::ImageWithView mLogLuminance;
    std::vector<Slot> mSlots;
    VmaAllocator mAllocator{};
    std::array<ImageAndView, 4> mInputs{};
};
}
