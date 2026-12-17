#pragma once

#include "../../Rhi/vulkan_context.hpp"
#include "../../Rhi/allocator.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace engine {
struct SkyboxStatus;

// The visible sky, scene IBL and DDGI always read the same published environment.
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
    };

    SkyEnvironment();
    ~SkyEnvironment();
    void Initialize(const labut2::VulkanContext&, const labut2::Allocator&, const Bindings&,
        const std::filesystem::path& fallback, const std::string& asset, SkyboxStatus&);
    // Call after retiring a frame slot, before recording any view of the new frame.
    bool Update(const Bindings&, const std::filesystem::path& fallback, std::string& asset,
        std::uint32_t reload, std::uint64_t submitted, std::uint64_t completed, SkyboxStatus&);
    Views Current() const;
    void Shutdown();
private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};
} // namespace engine
