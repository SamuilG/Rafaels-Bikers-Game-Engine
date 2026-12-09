#pragma once

#include "../../Rhi/vkimage.hpp"
#include "../../Rhi/vkobject.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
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
    void InvalidateHistory() { mHistoryValid = false; }

    // The caller retires the frame's descriptor slot and supplies readable
    // raster color. The output and both depth images keep their input layouts.
    void Record(VkCommandBuffer, FrameGraph*, std::size_t frameSlot, const ScanPointCloudDraw&,
        VkBuffer points, uint32_t count, const glm::mat4& clipFromWorld, bool restricted,
        float minRadiusPixels, const ImageAndView& depth, const ImageAndView& output,
        glm::vec2 depthMapping, bool srgbOutput,
        const ImageAndView& rasterColor, const ImageAndView& rasterDepth, uint64_t captureRevision);

private:
    struct HistoryFrame {
        labut2::ImageWithView color;
        labut2::ImageWithView depth;
    };
    struct FrameSets {
        VkDescriptorSet current;
        VkDescriptorSet previous;
    };

    std::array<labut2::ImageWithView, 2> mFull;
    std::array<labut2::ImageWithView, 2> mHalf;
    std::array<HistoryFrame, 2> mHistory;
    labut2::Sampler mSampler;
    labut2::DescriptorSetLayout mSetLayout;
    labut2::PipelineLayout mLayout;
    labut2::Pipeline mFilter, mClosure, mResolve;
    labut2::DescriptorPool mPool;
    std::vector<FrameSets> mSets;
    VkDevice mDevice = VK_NULL_HANDLE;
    VkExtent2D mExtent{}, mHalfExtent{};
    VkFormat mFormat = VK_FORMAT_UNDEFINED;
    glm::mat4 mPreviousClipFromWorld{1.0f};
    uint64_t mLastCaptureRevision = 0;
    std::size_t mHistoryIndex = 0;
    bool mLastRestricted = false;
    bool mHistoryValid = false;
};

} // namespace engine
