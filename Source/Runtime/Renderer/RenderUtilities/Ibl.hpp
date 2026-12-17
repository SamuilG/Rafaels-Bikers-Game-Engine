#pragma once
#include "../../Rhi/vkimage.hpp"
#include "../../Rhi/vkobject.hpp"
#include <cstdint>
#include <memory>

struct IblResources {
    labut2::ImageWithView prefilteredEnvMap;
    labut2::ImageWithView irradianceMap;
    labut2::ImageWithView brdfLut;
    labut2::Sampler sampler;
    std::uint32_t prefilteredMipLevels = 0;
};

struct IblBakeSettings {
    std::uint32_t prefilterSize = 128;
    std::uint32_t irradianceSize = 32;
    std::uint32_t brdfSize = 128;
    std::uint32_t environmentSamples = 512;
    std::uint32_t brdfSamples = 1024;
};

// Share immutable Vulkan state across sky captures. Descriptors, face views
// and synchronization remain owned by each job.
struct IblBakePipeline {
    labut2::DescriptorSetLayout descriptorLayout;
    labut2::PipelineLayout pipelineLayout;
    labut2::Pipeline pipeline;

    explicit IblBakePipeline(const labut2::VulkanContext& context,
        const char* shaderDirectory = "Assets/Shaders/spirv/");
};

// Render-thread job. The source image/view and command pool must stay valid
// until Finish or destruction. Uploads on the graphics queue can precede it
// directly, provided the source has a transfer -> fragment read barrier.
class IblBakeJob {
public:
    IblBakeJob(const labut2::VulkanContext& context, const labut2::Allocator& allocator,
        VkCommandPool commandPool, VkImageView sourceCube, bool bakeBrdf = false,
        const char* shaderDirectory = "Assets/Shaders/spirv/", const IblBakeSettings& settings = {});
    IblBakeJob(const labut2::VulkanContext& context, const labut2::Allocator& allocator,
        VkCommandPool commandPool, VkImageView sourceCube, bool bakeBrdf,
        std::shared_ptr<const IblBakePipeline> pipeline, const IblBakeSettings& settings);
    ~IblBakeJob();
    IblBakeJob(IblBakeJob&&) noexcept;
    IblBakeJob& operator=(IblBakeJob&&) noexcept;

    // Advance by one cube face when the previous submission has completed.
    bool Poll();
    // Test for safe cancellation without scheduling another face.
    bool CanDiscard() const;
    // Wait only for this job if needed. When bakeBrdf is false, transfer
    // the active environment's BRDF LUT into the result before publishing.
    IblResources Finish();

private:
    struct State;
    std::unique_ptr<State> state_;
};

// One-time graphics-queue bake, independent of the swapchain and frame size.
// All outputs are linear RGBA16F; source sRGB decoding happens during sampling.
IblResources create_ibl_resources(const labut2::VulkanContext& context,
    const labut2::Allocator& allocator, VkCommandPool commandPool, VkImageView sourceCube,
    const char* shaderDirectory = "Assets/Shaders/spirv/", const IblBakeSettings& settings = {});
