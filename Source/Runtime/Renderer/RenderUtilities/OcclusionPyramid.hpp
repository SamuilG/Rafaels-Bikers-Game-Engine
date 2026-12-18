#pragma once

#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/error.hpp"
#include "../../Rhi/load.hpp"
#include "../../Rhi/synch.hpp"
#include "../../Rhi/vkimage.hpp"
#include <array>
#include <utility>
#include <vector>

namespace engine {

// The prepass, reduction and culling dispatches share one graphics queue.
// Resize or replace the borrowed depth view only after draining this queue.
class OcclusionPyramid {
public:
    bool Configure(const labut2::VulkanContext& context, const labut2::Allocator& allocator,
                   VkExtent2D extent, VkImageView depth = VK_NULL_HANDLE) {
        if (!extent.width || !extent.height) return false;
        if (!mReduce.handle) {
            if (!Supported(context)) return false;
            CreatePipeline(context);
        }
        if (extent.width != mNative.width || extent.height != mNative.height) {
            CreateLevels(allocator, extent);
            mNative = extent;
            mDepths = {};
        }
        if (depth && depth != mDepths[0]) BindDepth(depth);
        return true;
    }

    // A directional shadow array has three equal-size depth sources. The
    // reduction only differs at mip zero. Pre-bind one immutable set per
    // source so we can reuse the entire pyramid within a submission.
    bool ConfigureLayers(const labut2::VulkanContext& context, const labut2::Allocator& allocator,
                         VkExtent2D extent, const std::array<VkImageView, 3>& depths) {
        for (auto view : depths) if (!view) return false;
        if (!Configure(context, allocator, extent, depths[0])) return false;
        for (size_t i = 1; i < depths.size(); ++i) {
            if (depths[i] == mDepths[i]) continue;
            BindLevel(mSets[kLevels + i - 1], 0, depths[i]);
            mDepths[i] = depths[i];
        }
        return true;
    }

    VkImageView View() const { return mPyramid.view; }
    VkSampler Sampler() const { return mSampler.handle; }
    uint32_t Levels() const { return mPyramid.image ? kLevels : 0; }

    // The caller transitions the current D32 attachment to depth-read-only
    // for compute sampling. View() is shader-read-only for compute on return.
    void Record(VkCommandBuffer cmd, VkImageView depth) {
        if (!mPyramid.image || !depth)
            throw labut2::Error("Configure the occlusion pyramid before changing depth attachments");
        if (!mDepths[0]) BindDepth(depth); // First use only. Never mutate a pending set.
        VkDescriptorSet first = mSets[0];
        if (mDepths[0] != depth) {
            if (depth == mDepths[1]) first = mSets[kLevels];
            else if (depth == mDepths[2]) first = mSets[kLevels + 1];
            else throw labut2::Error("Unbound occlusion depth attachment");
        }

        constexpr auto compute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        constexpr auto read = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        constexpr auto write = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        // Discard the old values, but wait for the previous cull to finish
        // sampling all mips before overwriting the single shared allocation.
        labut2::image_barrier(cmd, mPyramid.image, compute, read | write, VK_IMAGE_LAYOUT_UNDEFINED,
            compute, write, VK_IMAGE_LAYOUT_GENERAL, {VK_IMAGE_ASPECT_COLOR_BIT, 0, kLevels, 0, 1});
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mReduce.handle);
        for (uint32_t i = 0; i < kLevels; ++i) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mLayout.handle, 0, 1, i ? &mSets[i] : &first, 0, nullptr);
            vkCmdPushConstants(cmd, mLayout.handle, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(i), &i);
            vkCmdDispatch(cmd, ((mBase.width >> i) + 7) / 8, ((mBase.height >> i) + 7) / 8, 1);
            labut2::image_barrier(cmd, mPyramid.image, compute, write, VK_IMAGE_LAYOUT_GENERAL,
                compute, read, kSampled, {VK_IMAGE_ASPECT_COLOR_BIT, i, 1, 0, 1});
        }
    }

private:
    static constexpr uint32_t kLevels = 6; // 4, 8, 16, 32, 64, 128 native pixels.
    static constexpr uint32_t kSets = kLevels + 2;
    static constexpr auto kFormat = VK_FORMAT_R32_SFLOAT;
    static constexpr auto kSampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    static bool Supported(const labut2::VulkanContext& context) {
        uint32_t count{};
        vkGetPhysicalDeviceQueueFamilyProperties(context.physicalDevice, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(context.physicalDevice, &count, families.data());
        if (context.graphicsFamilyIndex >= count ||
            !(families[context.graphicsFamilyIndex].queueFlags & VK_QUEUE_COMPUTE_BIT)) return false;
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(context.physicalDevice, VK_FORMAT_D32_SFLOAT, &properties);
        if (!(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) return false;
        vkGetPhysicalDeviceFormatProperties(context.physicalDevice, kFormat, &properties);
        constexpr auto features = VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        return (properties.optimalTilingFeatures & features) == features;
    }

    static void Check(VkResult result, const char* operation) {
        if (result != VK_SUCCESS) throw labut2::Error("Occlusion pyramid: {} failed ({})", operation, int(result));
    }

    void CreatePipeline(const labut2::VulkanContext& context) {
        mDevice = context.device;
        constexpr VkDescriptorSetLayoutBinding bindings[] {
            {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}
        };
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.bindingCount = uint32_t(std::size(bindings));
        setInfo.pBindings = bindings;
        VkDescriptorSetLayout setLayout{};
        Check(vkCreateDescriptorSetLayout(mDevice, &setInfo, nullptr, &setLayout), "descriptor set layout");
        mSetLayout = labut2::DescriptorSetLayout(mDevice, setLayout);
        const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(uint32_t)};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &setLayout;
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &push;
        VkPipelineLayout layout{};
        Check(vkCreatePipelineLayout(mDevice, &layoutInfo, nullptr, &layout), "pipeline layout");
        mLayout = labut2::PipelineLayout(mDevice, layout);

        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_NEAREST;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.maxLod = VK_LOD_CLAMP_NONE;
        VkSampler sampler{};
        Check(vkCreateSampler(mDevice, &samplerInfo, nullptr, &sampler), "sampler");
        mSampler = labut2::Sampler(mDevice, sampler);

        // The engine's general descriptor pool does not include storage images.
        constexpr VkDescriptorPoolSize sizes[]{
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSets}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kSets}
        };
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets = kSets;
        poolInfo.poolSizeCount = uint32_t(std::size(sizes));
        poolInfo.pPoolSizes = sizes;
        VkDescriptorPool pool{};
        Check(vkCreateDescriptorPool(mDevice, &poolInfo, nullptr, &pool), "descriptor pool");
        mPool = labut2::DescriptorPool(mDevice, pool);
        for (auto& set : mSets) set = labut2::alloc_desc_set(context, pool, setLayout);

        const auto code = labut2::load_file_u32("Assets/Shaders/spirv/occlusion_reduce.comp.spv");
        VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        moduleInfo.codeSize = code.size() * sizeof(uint32_t);
        moduleInfo.pCode = code.data();
        VkShaderModule module{};
        Check(vkCreateShaderModule(mDevice, &moduleInfo, nullptr, &module), "shader module");
        const labut2::UniqueHandle<VkShaderModule, VkDevice, vkDestroyShaderModule> shader(mDevice, module);
        VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main"};
        info.layout = layout;
        VkPipeline pipeline{};
        Check(vkCreateComputePipelines(mDevice, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline), "compute pipeline");
        mReduce = labut2::Pipeline(mDevice, pipeline);
    }

    void CreateLevels(const labut2::Allocator& allocator, VkExtent2D extent) {
        // Align native extents to whole coarsest tiles. All following 2x2
        // reductions have even input dimensions and lose no edge texels.
        const auto padded = [](uint32_t n) {
            constexpr uint32_t alignment = 1u << (kLevels - 1);
            constexpr uint32_t tile = 4 * alignment;
            return ((n + tile - 1) / tile) * alignment;
        };
        const VkExtent2D base{padded(extent.width), padded(extent.height)};
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType = VK_IMAGE_TYPE_2D;
        info.format = kFormat;
        info.extent = {base.width, base.height, 1};
        info.mipLevels = kLevels;
        info.arrayLayers = 1;
        info.samples = VK_SAMPLE_COUNT_1_BIT;
        info.tiling = VK_IMAGE_TILING_OPTIMAL;
        info.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        VmaAllocationCreateInfo allocationInfo{};
        allocationInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        VkImage image{};
        VmaAllocation allocation{};
        Check(vmaCreateImage(allocator.allocator, &info, &allocationInfo, &image, &allocation, nullptr), "image allocation");
        labut2::Image texture(allocator.allocator, image, allocation);
        const auto view = [&](uint32_t first, uint32_t count) {
            VkImageViewCreateInfo create{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            create.image = image;
            create.viewType = VK_IMAGE_VIEW_TYPE_2D;
            create.format = kFormat;
            create.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, first, count, 0, 1};
            VkImageView result{};
            Check(vkCreateImageView(mDevice, &create, nullptr, &result), "image view");
            return result;
        };
        labut2::ImageWithView pyramid(std::move(texture), view(0, kLevels));
        std::array<labut2::ImageView, kLevels> levels;
        for (uint32_t i = 0; i < kLevels; ++i) levels[i] = labut2::ImageView(mDevice, view(i, 1));
        mBase = base;
        mPyramid = std::move(pyramid);
        mViews = std::move(levels);
    }

    void BindLevel(VkDescriptorSet set, uint32_t i, VkImageView depth) {
        const VkDescriptorImageInfo source{mSampler.handle, i ? mViews[i - 1].handle : depth,
            i ? kSampled : VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        const VkDescriptorImageInfo output{VK_NULL_HANDLE, mViews[i].handle, VK_IMAGE_LAYOUT_GENERAL};
        const VkWriteDescriptorSet writes[]{
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &source},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 1, 0, 1,
                VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &output}
        };
        vkUpdateDescriptorSets(mDevice, uint32_t(std::size(writes)), writes, 0, nullptr);
    }

    void BindDepth(VkImageView depth) {
        for (uint32_t i = 0; i < kLevels; ++i) BindLevel(mSets[i], i, depth);
        mDepths[0] = depth;
    }

    VkDevice mDevice{};
    std::array<VkImageView, 3> mDepths{};
    VkExtent2D mNative{}, mBase{};
    labut2::ImageWithView mPyramid;
    std::array<labut2::ImageView, kLevels> mViews;
    labut2::Sampler mSampler;
    labut2::DescriptorSetLayout mSetLayout;
    labut2::PipelineLayout mLayout;
    labut2::Pipeline mReduce;
    labut2::DescriptorPool mPool;
    std::array<VkDescriptorSet, kSets> mSets{};
};

} // namespace engine
