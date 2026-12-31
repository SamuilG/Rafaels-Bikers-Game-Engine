#pragma once
#include "setup.hpp"
#include "../../UserState/RenderSettings.hpp"
#include <glm/vec2.hpp>
#include <array>
#include <span>

namespace engine {
class FrameGraph;
class TemporalAntiAliasing;
class SsrDepthHierarchy;
class RtgiTrace;
class DdgiRenderer;

class ScreenSpaceGi {
public:
    struct Inputs {
        ImageAndView depth, normal, bright, albedo, emissiveMetallic, motion, color, ssao, material;
        const SsrDepthHierarchy* hierarchy{};
        VkDescriptorSetLayout sceneLayout{};
        bool traced{}, fullResolution{}, guided{}, hybrid{};
    };

    // The guided trace reads the same immutable previous-frame set as resolve.
    static labut2::DescriptorSetLayout CreateFilterLayout(VkDevice);
    bool NeedsConfigure(VkExtent2D, const Inputs&, const ScreenSpaceGiSettings&) const;
    void Configure(const labut2::VulkanWindow&, const labut2::Allocator&, const Inputs&,
        const ScreenSpaceGiSettings&, VkExtent2D extent);
    ImageAndView RadianceSource() const { return {mSource.image, mSource.view}; }
    // The input depth is depth-read-only; all other inputs are shader-read-only.
    void Record(VkCommandBuffer, const ImageAndView& output, const glsl::SceneUniform&,
        const ScreenSpaceGiSettings&, uint32_t frame, bool historyValid, bool editorBackdrop, VkDescriptorSet sceneSet, FrameGraph*,
        const RtgiTrace* trace = nullptr);

private:
    struct History {
        labut2::ImageWithView signal, guide, moments;
        VkDescriptorSet trace{}, temporal{}, spatial{}, composite{}, hybridComposite{};
    };
    struct Cascade {
        labut2::ImageWithView intervals;
        VkExtent2D extent{};
        VkDescriptorSet trace{}, resolve{};
    };
    void Draw(VkCommandBuffer, VkPipeline, VkDescriptorSet, VkExtent2D, std::span<const ImageAndView>,
        const void* parameters, VkDescriptorSet sceneSet = VK_NULL_HANDLE, VkPipelineLayout traceLayout = VK_NULL_HANDLE,
        VkDescriptorSet feedback = VK_NULL_HANDLE, VkDescriptorSet cache = VK_NULL_HANDLE) const;

    Inputs mInputs{};
    VkExtent2D mExtent{}, mTraceExtent{};
    labut2::ImageWithView mSource;
    // SSGI uses separate raw/filtered targets. RTGI alternates the same
    // pair so the previous spatial estimate survives until the final axis.
    std::array<labut2::ImageWithView, 2> mRadiance;
    glm::vec2 mLastProjectionOffset{};
    std::array<History, 2> mHistory;
    std::array<Cascade, RadianceCascadeSettings::kMaxCascadeCount> mCascades;
    int mCascadeCount{}, mProbeSpacing{}, mBaseDirections{};
    labut2::DescriptorSetLayout mSetLayout, mCompositeSetLayout;
    labut2::PipelineLayout mLayout, mCompositeLayout;
    labut2::Pipeline mTrace, mTemporal, mGuidedTemporal, mSpatial, mComposite, mBounceResolve;
    labut2::Pipeline mRcTrace, mRcResolve;
    labut2::Sampler mSampler;
    labut2::DescriptorPool mPool;
    bool mHistoryLayoutsReady = false;
};

struct ScreenSpaceGiFrame {
    ScreenSpaceGi& renderer;
    TemporalAntiAliasing& motion;
    const glsl::SceneUniform& scene;
    const ScreenSpaceGiSettings& settings;
    uint32_t frame;
    bool historyValid;
    VkDescriptorSet sceneSet;
    const RtgiTrace* trace{};
    DdgiRenderer* cache{}; // Probe updates only. This frame owns HDR composition.
};
}
