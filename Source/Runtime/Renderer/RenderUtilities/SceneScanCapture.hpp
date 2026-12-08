#pragma once

#include "../../Rhi/allocator.hpp"
#include "../../Rhi/vkbuffer.hpp"
#include "../../Rhi/vkimage.hpp"
#include "../../Rhi/vkobject.hpp"
#include "../../Rhi/vulkan_window.hpp"
#include <functional>
#include <glm/glm.hpp>

namespace engine {

class FrameGraph;

// Reconstructs unlit world-space returns from a small depth/albedo raster probe.
class SceneScanCapture {
public:
    static constexpr VkExtent2D Extent() { return kExtent; }
    static constexpr uint32_t Capacity() { return kReturnsPerCapture * kRetainedCaptures; }

    bool Configure(const labut2::VulkanWindow&, const labut2::Allocator&,
        VkPipelineLayout rigidLayout, VkPipelineLayout skinnedLayout);
    void Shutdown(); // Device work has completed.
    void Record(VkCommandBuffer, const glm::mat4& inverseViewProjection, const glm::vec3& origin,
        FrameGraph*, const std::function<void(VkPipeline rigid, VkPipeline skinned)>& drawGeometry);

    // Each vertex is two vec4s: world position (w marks validity) and linear albedo.
    VkBuffer Points() const { return mPoints.buffer; }
    uint32_t Count() const { return mCount; }
    uint32_t LatestFirst() const { return mLatestFirst; }
    uint32_t LatestCount() const { return mCount ? kReturnsPerCapture : 0; }
    void Clear() { mCount = mNext = mLatestFirst = mPhase = 0; }

private:
    static constexpr VkExtent2D kExtent{384, 216};
    static constexpr uint32_t kTileSize = 8;
    static constexpr uint32_t kReturnsPerCapture = (kExtent.width / kTileSize) * (kExtent.height / kTileSize);
    static constexpr uint32_t kRetainedCaptures = 200;

    labut2::ImageWithView mAlbedo, mDepth;
    labut2::Buffer mPoints;
    labut2::DescriptorSetLayout mSetLayout;
    labut2::PipelineLayout mCaptureLayout;
    labut2::Sampler mSampler;
    labut2::DescriptorPool mPool;
    labut2::Pipeline mRigid, mSkinned, mCapture;
    VkDescriptorSet mSet = VK_NULL_HANDLE;

    uint32_t mCount = 0;
    uint32_t mNext = 0;
    uint32_t mLatestFirst = 0;
    uint32_t mPhase = 0;
    bool mProbeInitialized = false;
    bool mUnsupported = false;
};

} // namespace engine
