#pragma once

#include "setup.hpp"
#include "DdgiMaterial.hpp"
#include "RayQueryScene.hpp"
#include "../../UserState/RenderSettings.hpp"
#include <memory>

namespace engine {
// A single diffuse path segment per sample. The guide, history, filtering
// and HDR targets are shared with the mutually exclusive screen-space pass.
class RtgiTrace {
public:
    struct Inputs {
        VkImageView depth, normal, mask;
        VkDescriptorSetLayout sceneLayout;
    };
    RtgiTrace();
    ~RtgiTrace();
    void Invalidate();
    void Shutdown();
    bool Prepare(const labut2::VulkanWindow&, const labut2::Allocator&, size_t slot, size_t frameCount,
        bool requested, const RayQueryScene*, const RtgiSettings&, Inputs, VkExtent2D,
        std::span<const RayQueryGeometry>, const EngineModel&, std::span<const DdgiTexture>, RtgiStatus&);
    bool ResetHistory() const;
    struct Dispatch {
        VkPipeline pipeline;
        VkPipelineLayout layout;
        VkDescriptorSet set;
        VkDeviceAddress cutouts;
        RtgiSettings settings;
        uint32_t rigidCount{}, skinnedCount{}, emitterCount{};
        uint64_t changedPoses{};
    };
    Dispatch Current() const;
private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
    std::string mFailure;
    RtgiSettings mFailedSettings{};
};
}
