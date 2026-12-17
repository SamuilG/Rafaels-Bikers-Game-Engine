#pragma once

#include "../../Rhi/vulkan_context.hpp"
#include "../../Rhi/allocator.hpp"
#include "Atmosphere.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace engine {
struct SkyboxStatus;
struct EnvironmentLightingSettings;

// IBL and DDGI share a complete published environment. The visible atmosphere
// and direct sun can advance while the next lighting snapshot is filtered.
class SkyEnvironment {
public:
    struct Bindings {
        VkCommandPool commands;
        VkDescriptorSetLayout sceneLayout, skyLayout;
        VkBuffer sceneUniform;
        VkSampler shadowSampler;
        VkImageView shadow;
    };
    struct Views {
        VkDescriptorSet scene, sky;
        VkImageView cube, irradiance;
        VkSampler sampler;
        AtmosphereData skySnapshot{};
    };

    SkyEnvironment();
    ~SkyEnvironment();
    void Initialize(const labut2::VulkanContext&, const labut2::Allocator&, const Bindings&,
        const std::filesystem::path& fallback, const std::string& asset, SkyboxStatus&, const SkyCapture& initial = {});
    // Call after retiring a frame slot, before recording any view of the new frame.
    bool Update(const Bindings&, const std::filesystem::path& fallback, EnvironmentLightingSettings& settings,
        std::uint32_t reload, std::uint64_t submitted, std::uint64_t completed, SkyboxStatus&, const SkyCapture& live);
    Views Current() const;
    void Shutdown();
private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};
} // namespace engine
