#pragma once

#include "../../Rhi/vkobject.hpp"
#include "../../UserState/SceneScannerSettings.hpp"
#include <glm/glm.hpp>
#include <cstdint>

namespace labut2 { class VulkanContext; }

namespace engine {

struct ScanPointCloudBeam {
    glm::vec3 origin{};
    uint32_t firstPoint = 0;
    uint32_t pointCount = 0;
};

enum class ScanPointCloudDepth { Scene, Unoccluded };
enum class ScanPointCloudStyle { Round, Gaussian, Captured, CapturedRestricted };
enum class ScanPointCloudSubset { All, RoundOnly, BeamOnly };

class ScanPointCloudDraw {
public:
    void Configure(const labut2::VulkanContext& context, VkFormat colorFormat, bool gaussianAccumulation = false);
    void Shutdown();

    // Each instance is world position (positive W marks a hit) and linear color, both vec4.
    // Captured styles read the packed normal from color.w and surface radius from position.w.
    // Record in a single-sample color pass. Scene mode needs the read-only scene depth attachment.
    // Unoccluded mode uses only the color attachment.
    void Draw(VkCommandBuffer cmd, VkBuffer points, uint32_t count, const glm::mat4& clipFromWorld,
        VkExtent2D extent, bool srgbOutput, ScanPointCloudBeam beam = {}, bool backdrop = true,
        ScanPointCloudDepth depth = ScanPointCloudDepth::Scene,
        ScanPointCloudStyle style = ScanPointCloudStyle::Round,
        float restrictedMinRadiusPixels = SceneScannerSettings::DefaultRestrictedMinRadiusPixels,
        ScanPointCloudSubset subset = ScanPointCloudSubset::All) const;

    // The first attachment adds color/weight and the second keeps the minimum scan guide.
    void DrawGaussianAccumulation(VkCommandBuffer cmd, VkBuffer points, uint32_t count,
        const glm::mat4& clipFromWorld, VkExtent2D extent, bool restricted, float restrictedMinRadiusPixels) const;

private:
    VkFormat mColorFormat = VK_FORMAT_UNDEFINED;
    labut2::PipelineLayout mLayout;
    labut2::Pipeline mSceneDepthPipeline;
    labut2::Pipeline mUnoccludedPipeline;
    labut2::Pipeline mGaussianAccumulationPipeline;
};

} // namespace engine
