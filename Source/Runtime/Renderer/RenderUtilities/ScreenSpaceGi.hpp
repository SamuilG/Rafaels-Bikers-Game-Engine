#pragma once
#include "setup.hpp"
#include "../../UserState/RenderSettings.hpp"
#include <array>
#include <span>

namespace engine {
class FrameGraph;
class TemporalAntiAliasing;

class ScreenSpaceGi {
public:
    struct Inputs {
        ImageAndView depth, normal, bright, albedo, emissiveMetallic, motion, color, ssr, ssao;
    };

    bool NeedsConfigure(VkExtent2D, const Inputs&) const;
    void Configure(const labut2::VulkanWindow&, const labut2::Allocator&, const Inputs&, VkExtent2D extent = {});
    ImageAndView RadianceSource() const { return {mSource.image, mSource.view}; }
    // The input depth is depth-read-only; all other inputs are shader-read-only.
    void Record(VkCommandBuffer, const ImageAndView& output, const glsl::SceneUniform&,
        const ScreenSpaceGiSettings&, uint32_t frame, bool historyValid, bool editorBackdrop, FrameGraph*);

private:
    struct History {
        labut2::ImageWithView signal, guide;
        VkDescriptorSet temporal{}, spatial{}, composite{};
    };
    void Draw(VkCommandBuffer, VkPipeline, VkDescriptorSet, VkExtent2D, std::span<const ImageAndView>,
        const void* parameters) const;

    Inputs mInputs{};
    VkExtent2D mExtent{}, mHalfExtent{};
    labut2::ImageWithView mSource;
    labut2::ImageWithView mRaw, mFiltered;
    std::array<History, 2> mHistory;
    labut2::DescriptorSetLayout mSetLayout;
    labut2::PipelineLayout mLayout;
    labut2::Pipeline mTrace, mTemporal, mSpatial, mComposite;
    labut2::Sampler mSampler;
    labut2::DescriptorPool mPool;
    VkDescriptorSet mTraceSet{};
    bool mHistoryLayoutsReady = false;
};

struct ScreenSpaceGiFrame {
    ScreenSpaceGi& renderer;
    TemporalAntiAliasing& motion;
    const glsl::SceneUniform& scene;
    const ScreenSpaceGiSettings& settings;
    uint32_t frame;
    bool historyValid;
};
}
