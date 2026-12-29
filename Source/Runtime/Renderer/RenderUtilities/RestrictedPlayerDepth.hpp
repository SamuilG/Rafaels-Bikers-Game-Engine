#pragma once

#include "setup.hpp"
#include <functional>

namespace engine {
class FrameGraph;
struct MsaaTargets;

// Private depth pass for selected geometry (player silhouette or parked scanner).
class RestrictedPlayerDepth {
public:
    bool NeedsConfigure(VkExtent2D extent, VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT) const;
    void Configure(const labut2::VulkanWindow&, const labut2::Allocator&, VkExtent2D extent,
        VkPipelineLayout rigidLayout, VkPipelineLayout skinnedLayout,
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT);
    void Shutdown(); // Device work has completed.

    ImageAndView Depth() const { return {mDepth.image, mDepth.view}; }
    VkExtent2D Extent() const { return mExtent; }
    // The callback supplies the regular rigid/skinned descriptors and push constants.
    // The written depth remains available for sampling or a read-only depth test.
    void Record(VkCommandBuffer, FrameGraph*,
        const std::function<void(VkPipeline rigid, VkPipeline skinned)>& drawGeometry,
        const MsaaTargets* msaa = nullptr, bool scanner = false);

private:
    labut2::ImageWithView mDepth;
    labut2::Pipeline mRigid, mSkinned;
    VkExtent2D mExtent{};
    VkSampleCountFlagBits mSamples = VK_SAMPLE_COUNT_1_BIT;
    bool mHasContents = false;
};

} // namespace engine
