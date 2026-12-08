#include "SsrDepthHierarchy.hpp"
#include "FullscreenEffectPipeline.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/synch.hpp"

namespace engine {
namespace {
constexpr VkFormat kFormat = VK_FORMAT_R32G32_SFLOAT;
constexpr auto kSampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto kColor = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

void Check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw labut2::Error("SSR depth hierarchy: {} failed ({})", operation, int(result));
}

VkImageView CreateView(VkDevice device, VkImage image, uint32_t firstLevel, uint32_t levelCount) {
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = image;
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    info.format = kFormat;
    info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, firstLevel, levelCount, 0, 1};
    VkImageView view{};
    Check(vkCreateImageView(device, &info, nullptr, &view), "image view");
    return view;
}
}

void SsrDepthHierarchy::Configure(const labut2::VulkanContext& context, const labut2::Allocator& allocator,
    ImageAndView depth, VkExtent2D extent) {
    if (mDepth.view == depth.view && mNativeExtent.width == extent.width && mNativeExtent.height == extent.height) return;
    mDepth = depth;
    mNativeExtent = extent;
    if (!mReduce.handle) {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(context.physicalDevice, kFormat, &properties);
        constexpr auto features = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        if ((properties.optimalTilingFeatures & features) != features) return;

        const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
            1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.bindingCount = 1;
        setInfo.pBindings = &binding;
        VkDescriptorSetLayout setLayout{};
        Check(vkCreateDescriptorSetLayout(context.device, &setInfo, nullptr, &setLayout), "descriptor set layout");
        mSetLayout = labut2::DescriptorSetLayout(context.device, setLayout);
        const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(uint32_t)};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &setLayout;
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &push;
        VkPipelineLayout layout{};
        Check(vkCreatePipelineLayout(context.device, &layoutInfo, nullptr, &layout), "pipeline layout");
        mLayout = labut2::PipelineLayout(context.device, layout);
        mReduce = CreateFullscreenEffectPipeline(context, layout, "Assets/Shaders/spirv/ssr_depth_reduce.frag.spv",
            kFormat, VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT);

        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_NEAREST;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.maxLod = VK_LOD_CLAMP_NONE;
        VkSampler sampler{};
        Check(vkCreateSampler(context.device, &samplerInfo, nullptr, &sampler), "sampler");
        mSampler = labut2::Sampler(context.device, sampler);
        mPool = labut2::create_descriptor_pool(context, kLevelCount, kLevelCount);
        for (auto& set : mSets) set = labut2::alloc_desc_set(context, mPool.handle, setLayout);
    }

    // Pad to a whole coarsest tile. Every mip then represents an exact native
    // pixel block even when the source extent is odd.
    constexpr uint32_t alignment = 1u << (kLevelCount - 1);
    const auto padded = [](uint32_t n) {
        constexpr uint32_t span = kBaseTileSize * alignment;
        return ((n + span - 1) / span) * alignment;
    };
    mExtent = {padded(extent.width), padded(extent.height)};
    VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = kFormat;
    imageInfo.extent = {mExtent.width, mExtent.height, 1};
    imageInfo.mipLevels = kLevelCount;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VmaAllocationCreateInfo allocationInfo{};
    allocationInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VkImage image{};
    VmaAllocation allocation{};
    Check(vmaCreateImage(allocator.allocator, &imageInfo, &allocationInfo, &image, &allocation, nullptr), "image allocation");
    labut2::Image texture(allocator.allocator, image, allocation);
    labut2::ImageWithView ranges(std::move(texture), CreateView(context.device, image, 0, kLevelCount));
    std::array<labut2::ImageView, kLevelCount> levels;
    for (uint32_t i = 0; i < kLevelCount; ++i)
        levels[i] = labut2::ImageView(context.device, CreateView(context.device, image, i, 1));
    mRanges = std::move(ranges);
    mLevels = std::move(levels);
    for (uint32_t i = 0; i < kLevelCount; ++i) {
        const VkDescriptorImageInfo source{mSampler.handle, i ? mLevels[i - 1].handle : depth.view, kSampled};
        const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, mSets[i], 0, 0, 1,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &source};
        vkUpdateDescriptorSets(context.device, 1, &write, 0, nullptr);
    }
}

void SsrDepthHierarchy::Record(VkCommandBuffer cmd, FrameGraphCapture& graph) const {
    if (!mRanges.image) return;
    using Access = FrameGraphCapture::Access;
    const VkImageSubresourceRange allLevels{VK_IMAGE_ASPECT_COLOR_BIT, 0, kLevelCount, 0, 1};
    labut2::image_barrier(cmd, mRanges.image,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, kColor, allLevels);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mReduce.handle);
    for (uint32_t i = 0; i < kLevelCount; ++i) {
        const VkExtent2D extent{mExtent.width >> i, mExtent.height >> i};
        if (graph) {
            const auto tile = std::to_string(kBaseTileSize << i) + " px";
            graph.Image(mRanges.image, "SSR depth range " + tile, extent, kFormat, 1, false, false, i);
            graph.Pass("SSR depth hierarchy / " + tile, "Screen-space reflections");
            graph.Viewport(extent);
            graph.Use(i ? mRanges.image : mDepth.image, Access::Sample, i ? i - 1 : 0);
            graph.Use(mRanges.image, Access::Color, i);
        }
        VkRenderingAttachmentInfo target{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        target.imageView = mLevels[i].handle;
        target.imageLayout = kColor;
        target.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        target.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
        info.renderArea.extent = extent;
        info.layerCount = 1;
        info.colorAttachmentCount = 1;
        info.pColorAttachments = &target;
        const VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1};
        const VkRect2D scissor{{0, 0}, extent};
        vkCmdBeginRendering(cmd, &info);
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mLayout.handle, 0, 1, &mSets[i], 0, nullptr);
        vkCmdPushConstants(cmd, mLayout.handle, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(i), &i);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRendering(cmd);
        labut2::image_barrier(cmd, mRanges.image,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, kColor,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, kSampled,
            {VK_IMAGE_ASPECT_COLOR_BIT, i, 1, 0, 1});
    }
}

void SsrDepthHierarchy::MarkSampled(FrameGraphCapture& graph) const {
    for (uint32_t i = 0; i < kLevelCount; ++i)
        graph.Use(mRanges.image, FrameGraphCapture::Access::Sample, i);
}
}
