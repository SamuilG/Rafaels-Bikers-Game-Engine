#pragma once

#include "setup.hpp"
#include "DdgiRenderer.hpp"
#include "RayQueryScene.hpp"
#include "../../UserState/RenderSettings.hpp"
#include <memory>

namespace engine {
// The first diffuse segment and optional hybrid continuation. The guide, history, filtering
// and HDR targets are shared with the mutually exclusive screen-space pass.
class RtgiTrace {
public:
    struct Inputs {
        VkImageView depth, normal, mask;
        VkDescriptorSetLayout sceneLayout;
        EmitterTable emitters{};
        uint32_t localShadowMask{};
        std::span<const GpuLight> lights{};
    };
    RtgiTrace();
    ~RtgiTrace();
    void Invalidate();
    void Shutdown();
    bool Prepare(const labut2::VulkanWindow&, const labut2::Allocator&, size_t slot, size_t frameCount,
        bool requested, const RayQueryScene*, const RtgiSettings&, Inputs, VkExtent2D,
        std::span<const RayQueryGeometry>, const EngineModel&, std::span<const DdgiTexture>, RtgiStatus&);
    // Two steps so a cache-only failure can keep the prepared single-bounce
    // dispatch. Only publish the read set once DDGI has a valid frame slot.
    bool PrepareCache(const labut2::VulkanWindow&, VkDescriptorSetLayout sceneLayout, size_t slot,
        DdgiRenderer::Inputs&, DdgiStatus&);
    void BindCache(VkDevice, size_t slot, const DdgiRenderer&);
    bool ResetHistory() const;
    struct Dispatch {
        VkPipeline pipeline;
        VkPipelineLayout layout;
        VkDescriptorSet set;
        VkDeviceAddress cutouts;
        RtgiSettings settings;
        uint32_t rigidCount{}, skinnedCount{}, emitterCount{};
        uint64_t changedPoses{};
        VkDescriptorSet cacheSet{};
        float cacheHistoryLimit = 1.f;
        uint32_t localShadowMask{};
        VkDeviceAddress reservoirs{};
        VkBuffer reservoirBuffer{};
        VkDeviceSize reservoirBytes{};
        bool relight{};
        VkDeviceSize counterOffset{};
        VkBuffer counterReadback{};
    };
    Dispatch Current() const;
private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
    std::string mFailure;
    RtgiSettings mFailedSettings{};
};
}
