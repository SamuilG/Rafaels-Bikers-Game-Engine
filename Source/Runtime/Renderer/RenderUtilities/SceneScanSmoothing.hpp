#pragma once

#include "../../Rhi/vkimage.hpp"
#include "../../Rhi/vkobject.hpp"
#include <array>
#include <cstddef>
#include <glm/glm.hpp>
#include <vector>

struct ImageAndView;

namespace labut2 {
class VulkanWindow;
}

namespace engine {

class FrameGraph;
class ScanPointCloudDraw;

class SceneScanSmoothing {
public:
    bool NeedsConfigure(VkExtent2D extent, VkFormat format) const;
    // Reconfigure and shut down only after previous frame resources are idle.
    void Configure(const labut2::VulkanWindow&, const labut2::Allocator&, VkExtent2D, VkFormat, std::size_t frameSlots);
    void Shutdown();

    // The caller retires the frame's descriptor slot. The output stays in
    // color-attachment layout and depth stays in read-only depth layout.
    void Record(VkCommandBuffer, FrameGraph*, std::size_t frameSlot, const ScanPointCloudDraw&,
        VkBuffer points, uint32_t count, const glm::mat4& clipFromWorld, bool restricted,
        float minRadiusPixels, const ImageAndView& depth, const ImageAndView& output,
        glm::vec2 depthMapping, bool srgbOutput) const;

private:
    std::array<labut2::ImageWithView, 2> mFull;
    std::array<labut2::ImageWithView, 2> mHalf;
    labut2::Sampler mSampler;
    labut2::DescriptorSetLayout mSetLayout;
    labut2::PipelineLayout mLayout;
    labut2::Pipeline mFilter, mResolve;
    labut2::DescriptorPool mPool;
    std::vector<VkDescriptorSet> mSets;
    VkDevice mDevice = VK_NULL_HANDLE;
    VkExtent2D mExtent{}, mHalfExtent{};
    VkFormat mFormat = VK_FORMAT_UNDEFINED;
};

} // namespace engine
