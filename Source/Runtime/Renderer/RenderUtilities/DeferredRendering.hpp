#pragma once
#include "setup.hpp"
#include "../FrameGraph.hpp"
#include "../../UserState/ContactShadowSettings.hpp"
#include <array>
#include <memory>
#include <string>

namespace engine {
class FrameGraphCapture;
// Only main-view opaque shading is deferred. Normal/depth and the two HDR
// outputs keep the existing contracts with forward surfaces and post effects.
class DeferredRendering {
public:
    DeferredRendering();
    ~DeferredRendering();
    bool NeedsConfigure(VkExtent2D extent, VkImageView normal, VkImageView depth) const;
    void Configure(const labut2::VulkanWindow&, const labut2::Allocator&, VkPipelineLayout geometryLayout,
        VkPipelineLayout skinnedLayout, VkDescriptorSetLayout sceneLayout, VkDescriptorSetLayout ssrLayout,
        VkImageView normal, VkImageView depth, VkExtent2D extent = {});
    void Shutdown(); // Device work has completed.
    void BeginGeometry(VkCommandBuffer, const ImageAndView& normal, const ImageAndView& depth, FrameGraphCapture&, bool resume = false);
    void EnableGi(const labut2::VulkanWindow&);
    bool RequestContacts(bool enabled);
    void PrepareContacts(const labut2::VulkanWindow&, const labut2::Allocator&, VkDescriptorSetLayout sceneLayout,
        std::size_t slot, std::size_t frameCount, VkAccelerationStructureKHR world, VkDeviceAddress cutouts, bool giSource,
        const ContactShadowSettings&, ContactShadowStatus&);
    // One TLAS descriptor for both the sun and the selected local lights.
    bool PrepareLocalVisibility(const labut2::VulkanWindow&, const labut2::Allocator&, VkDescriptorSetLayout sceneLayout,
        std::size_t slot, std::size_t frameCount, VkAccelerationStructureKHR world, VkDeviceAddress cutouts,
        bool giSource, uint32_t mask, float distance, uint32_t quality, std::string& message);
    void DisplayContacts(VkCommandBuffer, const ImageAndView& output, VkExtent2D, FrameGraph*) const;
    void Light(VkCommandBuffer, const glsl::SceneUniform&, VkDescriptorSet scene, const ImageAndView& color,
        const ImageAndView& bright, const ImageAndView& normal, const ImageAndView& depth,
        VkImage shadow, VkClearColorValue clearColor, FrameGraph*, ImageAndView giSource = {});
    VkPipelineLayout BindReflections(VkCommandBuffer, VkDescriptorSet scene, VkDescriptorSet trace, FrameGraphCapture&) const;
    ImageAndView Albedo() const { return {mImages[0].image, mImages[0].view}; }
    ImageAndView EmissiveMetallic() const { return {mImages[1].image, mImages[1].view}; }
    ImageAndView Material() const { return {mImages[2].image, mImages[2].view}; }
    VkPipeline GeometryPipeline() const { return mUseLocal ? mLocalGeometry[0].handle : mGeometry.handle; }
    VkPipeline InstancedGeometryPipeline() const { return mUseLocal ? mLocalGeometry[1].handle : mInstancedGeometry.handle; }
    VkPipeline SkinnedPipeline() const { return mUseLocal ? mLocalGeometry[2].handle : mSkinned.handle; }
    VkPipeline CheckpointPipeline() const { return mUseLocal ? mLocalGeometry[3].handle : mCheckpoint.handle; }
private:
    struct ContactPass;
    std::unique_ptr<ContactPass> mContacts;
    std::string mContactFailure, mLocalFailure;
    bool mUseLocal{};
    VkPipelineLayout mGeometryLayout{}, mSkinLayout{};
    std::array<labut2::Pipeline,4> mLocalGeometry;
    std::array<labut2::ImageWithView, 3> mImages; // Albedo/alpha, emissive/metallic, AO/dielectric specular.
    labut2::DescriptorSetLayout mSetLayout;
    labut2::PipelineLayout mLightLayout, mReflectionLayout;
    labut2::Pipeline mGeometry, mInstancedGeometry, mSkinned, mCheckpoint, mLighting, mGiLighting, mReflections;
    labut2::DescriptorPool mPool;
    labut2::Sampler mSampler;
    VkDescriptorSet mSet = VK_NULL_HANDLE;
    VkExtent2D mExtent{};
    VkImageView mNormal = VK_NULL_HANDLE, mDepth = VK_NULL_HANDLE;
};
}
