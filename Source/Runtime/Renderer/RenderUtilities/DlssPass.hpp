#pragma once

#include "../../Rhi/DlssNgx.hpp"
#include "setup.hpp"

namespace engine {
class FrameGraph;
class TemporalAntiAliasing;

class DlssPass {
public:
    void Initialize(const labut2::VulkanWindow& window) { mNgx.Initialize(window); }
    bool Configure(const labut2::VulkanWindow&, const labut2::Allocator&, labut2::DlssMode, VkExtent2D output);
    void BindInputs(const labut2::VulkanWindow&, VkImageView depth, VkImageView motion);
    void Reset();
    void Shutdown();
    void Record(VkCommandBuffer, const ImageAndView& color, const ImageAndView& depth,
        const TemporalAntiAliasing&, FrameGraph*);

    bool Available() const { return mNgx.Available(); }
    bool Failed() const { return mFailed; }
    bool NativeAa() const { return mMode == labut2::DlssMode::Dlaa; }
    const char* Status() const { return mNgx.Status(); }
    VkExtent2D InputExtent() const { return mInput; }
    VkExtent2D OutputExtent() const { return mOutput; }
    uint32_t JitterPhases() const;
    ImageAndView Color() const { return {mColor.image, mColor.view}; }
    ImageAndView Depth() const { return {mDepth.image, mDepth.view}; }
    ImageAndView Motion() const { return {mMotion.image, mMotion.view}; }

private:
    void PrepareMotion(VkCommandBuffer, const ImageAndView& depth, const TemporalAntiAliasing&, FrameGraph*);
    void ReconstructDepth(VkCommandBuffer, const ImageAndView&, float jitterX, float jitterY, FrameGraph*);

    labut2::DlssNgx mNgx;
    labut2::ImageWithView mColor, mDepth, mMotion;
    labut2::DescriptorSetLayout mInputLayout;
    labut2::PipelineLayout mPipelineLayout;
    labut2::Pipeline mDepthPipeline, mMotionPipeline;
    labut2::Sampler mInputSampler;
    labut2::DescriptorPool mPool;
    VkDescriptorSet mInputs = VK_NULL_HANDLE;
    VkExtent2D mInput{}, mOutput{};
    labut2::DlssMode mMode = labut2::DlssMode::Quality;
    bool mFailed = false;
};
}
