#pragma once

#include "../../Rhi/allocator.hpp"
#include "../../Rhi/vkbuffer.hpp"
#include "../../Rhi/vkimage.hpp"
#include "../../Rhi/vkobject.hpp"
#include "../../Rhi/vulkan_window.hpp"
#include "../../UserState/SceneScannerSettings.hpp"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <glm/glm.hpp>
#include <vector>

struct ImageAndView;

namespace engine {

class FrameGraph;

// Reconstructs world-space returns from an albedo probe or the shaded scene.
class SceneScanCapture {
public:
    static constexpr VkExtent2D Extent() { return kExtent; }
    static constexpr uint32_t Capacity() { return kCapacity; }
    static constexpr float MaxRange() { return 100.0f; }

    bool Configure(const labut2::VulkanWindow&, const labut2::Allocator&,
        VkPipelineLayout rigidLayout, VkPipelineLayout skinnedLayout, std::size_t frameSlots = 1);
    void Shutdown(); // Device work has completed.
    void Record(VkCommandBuffer, const glm::mat4& inverseViewProjection, const glm::vec3& origin,
        FrameGraph*, const std::function<void(VkPipeline rigid, VkPipeline skinned)>& drawGeometry);
    // Caller retires the descriptor slot and transitions the source images to shader-read layouts.
    void RecordLit(VkCommandBuffer, const glm::mat4& inverseViewProjection, const glm::vec3& origin,
        FrameGraph*, std::size_t frameSlot, const ImageAndView& color, const ImageAndView& depth,
        bool colorSrgbEncoded, const SceneScannerSettings& settings);

    // Two vec4s per return. Position.w is zero for misses and the world radius for surface splats.
    // Color.w is 1 for round points, 2 for camera-facing Gaussian points, or a packed normal for surface splats.
    VkBuffer Points() const { return mPoints.buffer; }
    uint32_t Count() const { return mCount; }
    bool HasGaussian() const { return mGaussianAge < Capacity(); }
    uint64_t GaussianRevision() const { return mGaussianRevision; }
    bool HasRound() const { return mRoundAge < Capacity(); }
    uint32_t LatestFirst() const { return mLatestFirst; }
    uint32_t LatestCount() const { return mLatestCount; }
    // Each capture begins with one distributed return per tile, even for a dense scan.
    uint32_t LatestBeamCount() const { return mLatestCount ? kReturnsPerCapture : 0; }
    void Clear() {
        mCount = mNext = mLatestFirst = mLatestCount = mPhase = 0;
        mGaussianAge = mRoundAge = Capacity();
        ++mGaussianRevision;
    }

private:
    static constexpr VkExtent2D kExtent{384, 216};
    static constexpr uint32_t kProbeTileSize = 8;
    static constexpr VkExtent2D kTileGrid{kExtent.width / kProbeTileSize, kExtent.height / kProbeTileSize};
    static constexpr uint32_t kReturnsPerCapture = kTileGrid.width * kTileGrid.height;
    // Retain two full Gaussian scans even at the maximum count.
    static constexpr uint32_t kCapacity = 2u * SceneScannerSettings::MaxGaussianSampleCount;
    static_assert(kExtent.width % kProbeTileSize == 0 && kExtent.height % kProbeTileSize == 0);

    void Dispatch(VkCommandBuffer, const glm::mat4& inverseViewProjection, const glm::vec3& origin,
        FrameGraph*, VkDescriptorSet, VkImage color, VkImage depth, uint32_t tileSize, uint32_t sampleCount,
        bool gaussian, bool colorSrgbEncoded, GaussianScanTemplate scanTemplate = GaussianScanTemplate::Horizontal,
        float centerDensity = SceneScannerSettings::MinGaussianCenterDensity);

    labut2::ImageWithView mAlbedo, mDepth;
    labut2::Buffer mPoints;
    labut2::DescriptorSetLayout mSetLayout;
    labut2::PipelineLayout mCaptureLayout;
    labut2::Sampler mSampler;
    labut2::DescriptorPool mPool;
    labut2::Pipeline mRigid, mSkinned, mCapture;
    VkDevice mDevice = VK_NULL_HANDLE;
    VkDescriptorSet mProbeSet = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> mLitSets;

    uint32_t mCount = 0;
    uint32_t mNext = 0;
    uint32_t mLatestFirst = 0;
    uint32_t mLatestCount = 0;
    uint32_t mPhase = 0;
    // Slots written after each style's latest capture, saturated once it has been overwritten.
    uint32_t mGaussianAge = kCapacity;
    uint32_t mRoundAge = kCapacity;
    uint64_t mGaussianRevision = 0;
    bool mProbeInitialized = false;
    bool mUnsupported = false;
};

} // namespace engine
