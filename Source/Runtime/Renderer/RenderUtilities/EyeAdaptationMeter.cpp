#include "EyeAdaptationMeter.hpp"
#include "FullscreenEffectPipeline.hpp"
#include "../FrameGraphCapture.hpp"

namespace {
constexpr VkFormat kLogFormat = VK_FORMAT_R32_SFLOAT;
constexpr std::size_t kSampleCount = std::size_t(engine::EyeAdaptationMeter::kExtent.width) * engine::EyeAdaptationMeter::kExtent.height;
constexpr VkDeviceSize kReadbackBytes = kSampleCount * sizeof(float);
constexpr VkImageSubresourceRange kColorRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
constexpr uint32_t kEditorBackdrop = 1;
constexpr uint32_t kApplyScreenEffects = 2;

void Check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) throw lut::Error("{} failed ({})", what, int(result));
}

VkImageMemoryBarrier2 ImageBarrier(VkImage image, VkPipelineStageFlags2 sourceStage, VkAccessFlags2 sourceAccess,
    VkImageLayout before, VkPipelineStageFlags2 targetStage, VkAccessFlags2 targetAccess, VkImageLayout after) {
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcStageMask = sourceStage;
    barrier.srcAccessMask = sourceAccess;
    barrier.dstStageMask = targetStage;
    barrier.dstAccessMask = targetAccess;
    barrier.oldLayout = before;
    barrier.newLayout = after;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = kColorRange;
    return barrier;
}
}

namespace engine {
void EyeAdaptationMeter::Configure(const lut::VulkanWindow& window, const lut::Allocator& allocator, std::size_t slots,
    const ImageAndView& hdr, const ImageAndView& metadata, const ImageAndView& ssr, const ImageAndView& ssao) {
    if (!mSetLayout.handle) {
        std::array<VkDescriptorSetLayoutBinding, 4> bindings{};
        for (uint32_t i = 0; i < bindings.size(); ++i)
            bindings[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.bindingCount = uint32_t(bindings.size());
        setInfo.pBindings = bindings.data();
        VkDescriptorSetLayout setLayout{};
        Check(vkCreateDescriptorSetLayout(window.device, &setInfo, nullptr, &setLayout), "Exposure meter descriptor layout");
        mSetLayout = lut::DescriptorSetLayout(window.device, setLayout);

        const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(uint32_t)};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pSetLayouts = &setLayout;
        layoutInfo.pPushConstantRanges = &push;
        VkPipelineLayout layout{};
        Check(vkCreatePipelineLayout(window.device, &layoutInfo, nullptr, &layout), "Exposure meter pipeline layout");
        mLayout = lut::PipelineLayout(window.device, layout);
        mPipeline = CreateFullscreenEffectPipeline(window, layout, "Assets/Shaders/spirv/eye_adaptation_meter.frag.spv",
            kLogFormat, VK_COLOR_COMPONENT_R_BIT);
        mSampler = create_post_proc_sampler(window);
        mLogLuminance = create_offscreen_buffer(window, allocator, kExtent, VK_IMAGE_USAGE_TRANSFER_SRC_BIT, kLogFormat);

        const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, uint32_t(bindings.size())};
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets = 1;
        poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes = &poolSize;
        VkDescriptorPool pool{};
        Check(vkCreateDescriptorPool(window.device, &poolInfo, nullptr, &pool), "Exposure meter descriptor pool");
        mPool = lut::DescriptorPool(window.device, pool);
        VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocate.descriptorPool = pool;
        allocate.descriptorSetCount = 1;
        allocate.pSetLayouts = &setLayout;
        Check(vkAllocateDescriptorSets(window.device, &allocate, &mSet), "Exposure meter descriptor set");
    }

    mAllocator = allocator.allocator;
    if (mSlots.size() != slots) {
        mSlots.clear();
        mSlots.resize(slots);
        for (auto& slot : mSlots) {
            slot.readback = lut::create_buffer(allocator, kReadbackBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT, VMA_MEMORY_USAGE_AUTO_PREFER_HOST);
            VmaAllocationInfo info{};
            vmaGetAllocationInfo(mAllocator, slot.readback.allocation, &info);
            slot.mapped = static_cast<const float*>(info.pMappedData);
            if (!slot.mapped) throw lut::Error("Exposure meter readback was not mapped");
        }
    }
    DiscardSamples();
    mInputs = {hdr, metadata, ssr, ssao};
    std::array<VkDescriptorImageInfo, 4> images{};
    std::array<VkWriteDescriptorSet, 4> writes{};
    for (uint32_t i = 0; i < mInputs.size(); ++i) {
        images[i] = {mSampler.handle, mInputs[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = mSet;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[i].pImageInfo = &images[i];
    }
    vkUpdateDescriptorSets(window.device, uint32_t(writes.size()), writes.data(), 0, nullptr);
}

void EyeAdaptationMeter::Record(VkCommandBuffer cmd, std::size_t slotIndex, bool editorBackdrop, bool applyScreenEffects,
    FrameGraph* frameGraph) {
    if (slotIndex >= mSlots.size()) return;
    auto& slot = mSlots[slotIndex];
    FrameGraphCapture graph(frameGraph);
    using Access = FrameGraph::Access;
    if (frameGraph) {
        frameGraph->RegisterTexture(FrameGraphCapture::Key(mLogLuminance.image), "Log luminance samples",
            {kExtent.width, kExtent.height, 1, 1, sizeof(float), "R32F", false, false});
    }
    graph.Pass("Eye adaptation metering", "Post process");
    graph.Use(mLogLuminance.image, Access::Color);

    const std::size_t inputCount = applyScreenEffects ? mInputs.size() : 2;
    std::array<VkImageMemoryBarrier2, 5> barriers{};
    for (std::size_t i = 0; i < inputCount; ++i) {
        const auto image = mInputs[i].image;
        graph.Use(image, Access::Sample);
        barriers[i] = ImageBarrier(image, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    // The small target is shared across submissions. Wait for the prior copy
    // before discarding it, even when the next readback uses a different slot.
    barriers[inputCount] = ImageBarrier(mLogLuminance.image, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
        VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    dependency.imageMemoryBarrierCount = uint32_t(inputCount + 1);
    dependency.pImageMemoryBarriers = barriers.data();
    vkCmdPipelineBarrier2(cmd, &dependency);

    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    attachment.imageView = mLogLuminance.view;
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    const VkViewport viewport{0, 0, float(kExtent.width), float(kExtent.height), 0, 1};
    const VkRect2D scissor{{}, kExtent};
    VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
    rendering.renderArea = scissor;
    rendering.layerCount = rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &attachment;
    vkCmdBeginRendering(cmd, &rendering);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mPipeline.handle);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mLayout.handle, 0, 1, &mSet, 0, nullptr);
    const uint32_t flags = (editorBackdrop ? kEditorBackdrop : 0) | (applyScreenEffects ? kApplyScreenEffects : 0);
    vkCmdPushConstants(cmd, mLayout.handle, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(flags), &flags);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);

    const auto toCopy = ImageBarrier(mLogLuminance.image, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
        VK_ACCESS_2_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &toCopy;
    vkCmdPipelineBarrier2(cmd, &dependency);
    graph.Pass("Eye adaptation readback", "Transfer");
    graph.Use(mLogLuminance.image, Access::CopySource);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {kExtent.width, kExtent.height, 1};
    vkCmdCopyImageToBuffer(cmd, mLogLuminance.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, slot.readback.buffer, 1, &copy);

    VkBufferMemoryBarrier2 toHost{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
    toHost.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    toHost.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    toHost.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    toHost.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    toHost.srcQueueFamilyIndex = toHost.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toHost.buffer = slot.readback.buffer;
    toHost.size = kReadbackBytes;
    dependency.imageMemoryBarrierCount = 0;
    dependency.pImageMemoryBarriers = nullptr;
    dependency.bufferMemoryBarrierCount = 1;
    dependency.pBufferMemoryBarriers = &toHost;
    vkCmdPipelineBarrier2(cmd, &dependency);
    slot.pending = true;
}

std::span<const float> EyeAdaptationMeter::Read(std::size_t slotIndex) {
    if (slotIndex >= mSlots.size() || !mSlots[slotIndex].pending) return {};
    auto& slot = mSlots[slotIndex];
    Check(vmaInvalidateAllocation(mAllocator, slot.readback.allocation, 0, kReadbackBytes), "Exposure meter invalidate");
    slot.pending = false;
    return {slot.mapped, kSampleCount};
}

void EyeAdaptationMeter::DiscardSamples() {
    for (auto& slot : mSlots) slot.pending = false;
}

void EyeAdaptationMeter::Shutdown() {
    mSlots.clear();
    mLogLuminance = {};
    mPool = {};
    mSet = {};
    mSampler = {};
    mPipeline = {};
    mLayout = {};
    mSetLayout = {};
    mAllocator = {};
    mInputs = {};
}
}
