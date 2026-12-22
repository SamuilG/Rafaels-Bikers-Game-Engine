#include "AntiAliasing.hpp"
#include "Transparency.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/load.hpp"
#include "../../Rhi/error.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <system_error>
#include <thread>
#include <utility>

namespace {
namespace lut = labut2;
constexpr VkFormat temporalFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
void check(VkResult r, const char* op) { if (r != VK_SUCCESS) throw lut::Error("{} failed ({})", op, int(r)); }
lut::ImageWithView image(const lut::VulkanContext& context, const lut::Allocator& allocator,
    VkExtent2D extent, VkFormat format, VkSampleCountFlagBits samples, VkImageUsageFlags usage) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D; info.format = format;
    info.extent = {extent.width, extent.height, 1}; info.mipLevels = info.arrayLayers = 1;
    info.samples = samples; info.tiling = VK_IMAGE_TILING_OPTIMAL; info.usage = usage;
    VmaAllocationCreateInfo ai{}; ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    VkImage handle{}; VmaAllocation allocation{};
    check(vmaCreateImage(allocator.allocator, &info, &ai, &handle, &allocation, nullptr), "AA image");
    lut::Image owner(allocator.allocator, handle, allocation);
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = handle; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = format;
    vi.subresourceRange = {VkImageAspectFlags(format == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1};
    VkImageView view{}; check(vkCreateImageView(context.device, &vi, nullptr, &view), "AA image view");
    return lut::ImageWithView(std::move(owner), view);
}
void barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout before, VkImageLayout after,
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = before; b.newLayout = after; b.image = image;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.subresourceRange = {aspect, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        0, 0, nullptr, 0, nullptr, 1, &b);
}
lut::DescriptorSetLayout setLayout(VkDevice device, const std::vector<VkDescriptorSetLayoutBinding>& bindings) {
    VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    info.bindingCount = uint32_t(bindings.size()); info.pBindings = bindings.data();
    VkDescriptorSetLayout result{}; check(vkCreateDescriptorSetLayout(device, &info, nullptr, &result), "AA descriptor layout");
    return lut::DescriptorSetLayout(device, result);
}
lut::PipelineLayout pipeLayout(VkDevice device, VkDescriptorSetLayout set) {
    VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    info.setLayoutCount = 1; info.pSetLayouts = &set;
    VkPipelineLayout result{}; check(vkCreatePipelineLayout(device, &info, nullptr, &result), "AA pipeline layout");
    return lut::PipelineLayout(device, result);
}
enum class VertexInput { Fullscreen, Rigid, Skinned, Static };
lut::Pipeline pipeline(VkDevice device, VkPipelineLayout layout, const char* directory, const char* vert,
    const char* frag, VertexInput input, bool rgbOnly = false) {
    using Shader = lut::UniqueHandle<VkShaderModule, VkDevice, vkDestroyShaderModule>;
    std::array<Shader, 2> modules;
    VkPipelineShaderStageCreateInfo stages[2]{};
    const char* names[]{vert, frag};
    for (uint32_t i = 0; i < 2; ++i) {
        auto code = lut::load_file_u32((std::filesystem::path(directory) / names[i]).string().c_str());
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize = code.size() * sizeof(uint32_t); info.pCode = code.data();
        VkShaderModule module{}; check(vkCreateShaderModule(device, &info, nullptr, &module), "AA shader");
        modules[i] = Shader(device, module);
        stages[i] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stages[i].stage = i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
        stages[i].module = module; stages[i].pName = "main";
    }
    VkVertexInputBindingDescription bindings[]{{0, sizeof(glm::vec3), VK_VERTEX_INPUT_RATE_VERTEX},
        {1, sizeof(glm::uvec4), VK_VERTEX_INPUT_RATE_VERTEX}, {2, sizeof(glm::vec4), VK_VERTEX_INPUT_RATE_VERTEX}};
    VkVertexInputAttributeDescription attributes[5]{{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
        {1, 1, VK_FORMAT_R32G32B32A32_UINT, 0}, {2, 2, VK_FORMAT_R32G32B32A32_SFLOAT, 0}};
    VkPipelineVertexInputStateCreateInfo vertex{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    if (input != VertexInput::Fullscreen) {
        vertex.vertexBindingDescriptionCount = vertex.vertexAttributeDescriptionCount = input == VertexInput::Skinned ? 3 : 1;
        if (input == VertexInput::Static) {
            bindings[1] = {1, sizeof(glm::mat4), VK_VERTEX_INPUT_RATE_INSTANCE};
            for (uint32_t i = 0; i < 4; ++i)
                attributes[i + 1] = {i + 1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, i * uint32_t(sizeof(glm::vec4))};
            vertex.vertexBindingDescriptionCount = 2;
            vertex.vertexAttributeDescriptionCount = 5;
        }
        vertex.pVertexBindingDescriptions = bindings; vertex.pVertexAttributeDescriptions = attributes;
    }
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL; raster.cullMode = VK_CULL_MODE_NONE; raster.lineWidth = 1;
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend{}; blend.colorWriteMask = rgbOnly ? 7 : 15;
    VkPipelineColorBlendStateCreateInfo blending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blending.attachmentCount = 1; blending.pAttachments = &blend;
    const VkDynamicState states[]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2; dynamic.pDynamicStates = states;
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = 1; rendering.pColorAttachmentFormats = &temporalFormat;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &rendering; info.layout = layout; info.stageCount = 2; info.pStages = stages;
    info.pVertexInputState = &vertex; info.pInputAssemblyState = &assembly; info.pViewportState = &viewport;
    info.pRasterizationState = &raster; info.pMultisampleState = &samples;
    info.pColorBlendState = &blending; info.pDynamicState = &dynamic;
    VkPipeline result{}; check(vkCreateGraphicsPipelines(device, {}, 1, &info, nullptr, &result), "AA pipeline");
    return lut::Pipeline(device, result);
}
void upload(const lut::Allocator& allocator, lut::Buffer& buffer, const void* data, size_t size) {
    if (!size) return;
    void* mapped{}; check(vmaMapMemory(allocator.allocator, buffer.allocation, &mapped), "AA buffer map");
    std::memcpy(mapped, data, size);
    check(vmaFlushAllocation(allocator.allocator, buffer.allocation, 0, size), "AA buffer flush");
    vmaUnmapMemory(allocator.allocator, buffer.allocation);
}
}

namespace engine {
MsaaSupport QueryMsaaSupport(VkPhysicalDevice device) {
    VkPhysicalDeviceDepthStencilResolveProperties resolve{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES};
    VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2}; props.pNext = &resolve;
    vkGetPhysicalDeviceProperties2(device, &props);
    MsaaSupport result;
    if (resolve.supportedDepthResolveModes & VK_RESOLVE_MODE_MIN_BIT) result.depthResolve = VK_RESOLVE_MODE_MIN_BIT;
    else if (resolve.supportedDepthResolveModes & VK_RESOLVE_MODE_SAMPLE_ZERO_BIT) result.depthResolve = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
    if (result.depthResolve == VK_RESOLVE_MODE_NONE) return result;
    uint32_t supported = props.properties.limits.framebufferColorSampleCounts & props.properties.limits.framebufferDepthSampleCounts;
    for (auto format : {VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_D32_SFLOAT}) {
        VkImageFormatProperties imageProps{};
        auto usage = format == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        if (vkGetPhysicalDeviceImageFormatProperties(device, format, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL,
            usage, 0, &imageProps) != VK_SUCCESS) return result;
        supported &= imageProps.sampleCounts;
    }
    result.sampleCounts = 1 | (supported & (2 | 4 | 8));
    return result;
}
uint32_t SelectMsaaSamples(uint32_t requested, uint32_t supported) {
    for (uint32_t count : {8u, 4u, 2u, 1u}) if (count <= requested && (count & supported)) return count;
    return 1;
}
namespace {
glm::vec2 HaltonJitter(uint32_t frame, uint32_t phases) {
    auto halton = [](uint32_t n, uint32_t base) {
        float value = 0, fraction = 1;
        while (n) { fraction /= float(base); value += fraction * float(n % base); n /= base; }
        return value;
    };
    const uint32_t n = frame % phases + 1;
    return {halton(n, 2) - 0.5f, halton(n, 3) - 0.5f};
}
}
glm::vec2 TemporalJitter(uint32_t frame) { return HaltonJitter(frame, 16); }
void MsaaTargets::Configure(const lut::VulkanContext& context, const lut::Allocator& allocator,
    VkExtent2D extent, uint32_t count, VkResolveModeFlagBits mode) {
    for (auto& color : colors) color = {};
    depth = {}; samples = VkSampleCountFlagBits(count); depthResolve = mode;
    if (count == 1) return;
    for (auto& color : colors) color = image(context, allocator, extent, VK_FORMAT_R16G16B16A16_SFLOAT,
        samples, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    depth = image(context, allocator, extent, VK_FORMAT_D32_SFLOAT, samples, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
}
void MsaaTargets::Attach(VkCommandBuffer cmd, VkRenderingAttachmentInfo* attachments, VkRenderingAttachmentInfo& depthAttachment) const {
    if (samples == VK_SAMPLE_COUNT_1_BIT) return;
    for (size_t i = 0; i < colors.size(); ++i) {
        barrier(cmd, colors[i].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        auto& a = attachments[i];
        a.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT; a.resolveImageView = a.imageView;
        a.resolveImageLayout = a.imageLayout; a.imageView = colors[i].view;
        a.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    }
    AttachDepth(cmd, depthAttachment);
}
void MsaaTargets::AttachDepth(VkCommandBuffer cmd, VkRenderingAttachmentInfo& depthAttachment) const {
    if (samples == VK_SAMPLE_COUNT_1_BIT) return;
    barrier(cmd, depth.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_ASPECT_DEPTH_BIT);
    depthAttachment.resolveMode = depthResolve; depthAttachment.resolveImageView = depthAttachment.imageView;
    depthAttachment.resolveImageLayout = depthAttachment.imageLayout; depthAttachment.imageView = depth.view;
    depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
}
void TemporalAntiAliasing::Initialize(const lut::VulkanContext& context, const char* directory) {
    static_assert(sizeof(Uniform) == 352 && offsetof(Uniform, checkpointWave) == 304 && sizeof(Object) == 144);
    const auto both = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    mMotionSetLayout = setLayout(context.device, {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, both, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}});
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for (uint32_t i = 0; i < 4; ++i) bindings.push_back({i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr});
    bindings.push_back({4, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr});
    bindings.push_back({5, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr});
    mResolveSetLayout = setLayout(context.device, bindings);
    mMotionLayout = pipeLayout(context.device, mMotionSetLayout.handle);
    mResolveLayout = pipeLayout(context.device, mResolveSetLayout.handle);
    mMotionPipe = pipeline(context.device, mMotionLayout.handle, directory, "taa_motion.vert.spv", "taa_motion.frag.spv", VertexInput::Rigid);
    mSkinnedMotionPipe = pipeline(context.device, mMotionLayout.handle, directory, "taa_motion_skinned.vert.spv", "taa_motion.frag.spv", VertexInput::Skinned);
    try {
        mStaticMotionPipe = pipeline(context.device, mMotionLayout.handle, directory, "taa_motion_static.vert.spv", "taa_motion.frag.spv", VertexInput::Static);
    } catch (const lut::Error&) {
        // Older shader bundles still support the complete CPU-prepared rigid path.
        mStaticMotionPipe = {};
    }
    mResolvePipe = pipeline(context.device, mResolveLayout.handle, directory, "fullscreen.vert.spv", "taa.frag.spv", VertexInput::Fullscreen);
    mCopyPipe = pipeline(context.device, mResolveLayout.handle, directory, "fullscreen.vert.spv", "taa_copy.frag.spv", VertexInput::Fullscreen, true);
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.minFilter = info.magFilter = VK_FILTER_LINEAR;
    info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler sampler{}; check(vkCreateSampler(context.device, &info, nullptr, &sampler), "TAA sampler");
    mSampler = lut::Sampler(context.device, sampler);
    info.minFilter = info.magFilter = VK_FILTER_NEAREST;
    check(vkCreateSampler(context.device, &info, nullptr, &sampler), "TAA depth sampler");
    mDepthSampler = lut::Sampler(context.device, sampler);
}
void TemporalAntiAliasing::Resize(const lut::VulkanContext& context, const lut::Allocator& allocator, VkExtent2D extent, size_t slots) {
    mDevice = context.device;
    mGraphicsFamily = context.graphicsFamilyIndex;
    const char* disable = std::getenv("STEER_DISABLE_PARALLEL_RECORDING");
    mRecorderUnavailable = std::thread::hardware_concurrency() < 4 || (disable && std::strcmp(disable, "1") == 0);
    mFrames.clear(); mPool = {}; mExtent = extent;
    const auto usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    for (auto& history : mHistory) history = image(context, allocator, extent, temporalFormat, VK_SAMPLE_COUNT_1_BIT, usage);
    mMotion = image(context, allocator, extent, temporalFormat, VK_SAMPLE_COUNT_1_BIT,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    VkDescriptorPoolSize sizes[]{{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, uint32_t(slots * 11)},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, uint32_t(slots * 3)}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, uint32_t(slots * 2)}};
    VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    info.maxSets = uint32_t(slots * 3); info.poolSizeCount = 3; info.pPoolSizes = sizes;
    VkDescriptorPool pool{}; check(vkCreateDescriptorPool(context.device, &info, nullptr, &pool), "TAA descriptor pool");
    mPool = lut::DescriptorPool(context.device, pool); mFrames.resize(slots);
    for (auto& frame : mFrames) {
        frame.uniform = lut::create_buffer(allocator, sizeof(Uniform), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
        VkDescriptorSetLayout layouts[]{mMotionSetLayout.handle, mResolveSetLayout.handle, mResolveSetLayout.handle};
        VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocate.descriptorPool = pool; allocate.descriptorSetCount = 3; allocate.pSetLayouts = layouts;
        VkDescriptorSet sets[3]; check(vkAllocateDescriptorSets(context.device, &allocate, sets), "TAA descriptors");
        frame.motionSet = sets[0]; frame.resolveSets[0] = sets[1]; frame.resolveSets[1] = sets[2];
    }
    mHistoryInitialized = {}; mReadHistory = 0; ResetHistory();
}
void TemporalAntiAliasing::ResetHistory() {
    mHistoryValid = mHaveCamera = false; mFrameNumber = 0; mJitter = {};
    mPreviousObjects.Begin(0); mPreviousBones.clear();
}
void TemporalAntiAliasing::Shutdown() {
    mRecorder.reset();
    mFrames.clear(); mPool = {}; mMotion = {};
    for (auto& history : mHistory) history = {};
    mMotionPipe = {}; mSkinnedMotionPipe = {}; mStaticMotionPipe = {}; mResolvePipe = {}; mCopyPipe = {};
    mMotionLayout = {}; mResolveLayout = {}; mMotionSetLayout = {}; mResolveSetLayout = {};
    mSampler = {}; mDepthSampler = {}; ResetHistory();
}
bool TemporalAntiAliasing::BeginFrame(const RenderSettings& settings, const glm::mat4& view, const glm::mat4& projection,
    glm::vec2 viewport, const void* scene, bool enabled, bool jitterEnabled, uint32_t jitterPhases, VkExtent2D activeExtent) {
    // The scanner overlay is drawn after temporal resolve.
    mLastSettings.sceneScanner = settings.sceneScanner;
    bool cut = mEnabled != enabled || scene != mLastScene || !(settings == mLastSettings) || viewport != mLastViewport;
    cut |= activeExtent.width != mActiveExtent.width || activeExtent.height != mActiveExtent.height;
    mActiveExtent = activeExtent;
    if (mHaveCamera) {
        const glm::mat4 world = glm::inverse(view), lastWorld = glm::inverse(mLastView);
        cut |= glm::length(glm::vec3(world[3] - lastWorld[3])) > 5.0f;
        cut |= glm::dot(glm::normalize(glm::vec3(world[2])), glm::normalize(glm::vec3(lastWorld[2]))) < 0.7f;
        // Previous VP reprojection also handles smooth gameplay FOV changes.
        // Reset only for a projection cut, rather than every auto-FOV frame.
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 4; ++row)
                cut |= std::abs(projection[column][row] - mLastProjection[column][row]) >
                    0.15f * std::max(std::abs(mLastProjection[column][row]), 0.1f);
    }
    if (cut || !enabled) ResetHistory();
    mEnabled = enabled; mLastScene = scene; mLastSettings = settings;
    mLastView = view; mLastProjection = projection; mLastViewport = viewport; mHaveCamera = enabled;
    mJitter = enabled && jitterEnabled ? HaltonJitter(mFrameNumber, jitterPhases) : glm::vec2(0);
    return enabled;
}
void TemporalAntiAliasing::ObjectHistory::Begin(size_t count) {
    heads.assign(count ? std::bit_ceil(count) : 0, UINT32_MAX);
    entries.clear(); objects.clear();
    entries.reserve(count); objects.reserve(count);
}
size_t TemporalAntiAliasing::ObjectHistory::Bucket(const RenderBatch& batch) const {
    // Imported entity and mesh indices often increase together. Mix their
    // high bits down before masking, including Flecs' entity generation.
    const auto key = batch.entityId + uint64_t(batch.meshIndex) * 0x9e3779b97f4a7c15ull;
    return (key ^ (key >> 32)) & (heads.size() - 1);
}
const TemporalAntiAliasing::Object* TemporalAntiAliasing::ObjectHistory::Find(const RenderBatch& batch) const {
    if (heads.empty() || !batch.entityId) return nullptr;
    for (auto i = heads[Bucket(batch)]; i != UINT32_MAX; i = entries[i].next) {
        const auto& entry = entries[i];
        if (entry.entity == batch.entityId && entry.mesh == batch.meshIndex && entry.clone == batch.isPortalClone)
            return &objects[i];
    }
    return nullptr;
}
void TemporalAntiAliasing::ObjectHistory::Append(const RenderBatch& batch, const Object& object) {
    // Newest first preserves the previous map's last-write-wins semantics.
    auto& head = heads[Bucket(batch)];
    entries.push_back({batch.entityId, batch.meshIndex, head, batch.isPortalClone});
    head = uint32_t(objects.size());
    objects.push_back(object);
}
void TemporalAntiAliasing::Prepare(const lut::VulkanContext& context, const lut::Allocator& allocator, size_t slot,
    const glm::mat4& vp, const glm::mat4& projection, const std::vector<RenderBatch>& opaque,
    const std::vector<RenderBatch>& skinned, const std::vector<glm::mat4>& bones, VkImageView color, VkImageView depth,
    const glsl::CheckpointWaveParameters& checkpointWave, VkImageView reactive,
    std::span<const EngineMaterial> materials, bool portal, glm::vec2 checkpointTiming) {
    auto& frame = mFrames.at(slot); frame.colorView = color; frame.draws.clear();
    frame.portal = portal;
    const auto count = opaque.size() + skinned.size();
    frame.draws.reserve(count);
    mPendingObjects.Begin(count);
    auto& objects = mPendingObjects.objects;
    auto& packedBones = mPackedBones;
    packedBones.reserve(bones.size() + mPreviousBones.size());
    packedBones.assign(bones.begin(), bones.end());
    const uint32_t previousBase = uint32_t(packedBones.size());
    packedBones.insert(packedBones.end(), mPreviousBones.begin(), mPreviousBones.end());
    if (packedBones.empty()) packedBones.push_back(glm::mat4(1));
    auto append = [&](const auto& batches, bool skin) {
        for (const auto& batch : batches) {
            if ((portal && batch.mainViewOnly) || IsBlendMaterial(batch.materialIndex, materials)) continue;
            if (skin && batch.boneBaseIndex >= bones.size()) continue;
            // Copies created for portal crossings are reactive; the moving clip
            // boundary and dither coverage must not reuse another surface's history.
            const bool displaced = batch.mainViewOnly && checkpointWave.Active();
            // A held sample can jump between poses. Keep the current depth coverage but reject its old color.
            const auto* old = mHistoryValid && !displaced && !batch.isPortalClone && batch.ditherFade >= 1.0f &&
                glm::dot(batch.clipPlane, batch.clipPlane) < 0.0001f ? mPreviousObjects.Find(batch) : nullptr;
            const bool valid = old && (!skin || old->bones.x < mPreviousBones.size());
            frame.draws.push_back({batch.meshIndex, uint32_t(objects.size()), skin});
            mPendingObjects.Append(batch, {batch.transform, valid ? old->currentModel : batch.transform,
                {batch.boneBaseIndex, valid && skin ? previousBase + old->bones.x : batch.boneBaseIndex, displaced ? 1u : 0u, valid ? 1u : 0u}});
        }
    };
    append(opaque, false);
    frame.rigidCount = frame.draws.size();
    append(skinned, true);
    if (objects.empty()) objects.push_back({});
    auto ensure = [&](lut::Buffer& buffer, size_t& capacity, size_t bytes) {
        if (capacity >= bytes) return;
        capacity = std::max(bytes, capacity * 2);
        buffer = lut::create_buffer(allocator, capacity, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
    };
    ensure(frame.objects, frame.objectCapacity, objects.size() * sizeof(Object));
    ensure(frame.bones, frame.boneCapacity, packedBones.size() * sizeof(glm::mat4));
    const auto extent = ActiveExtent();
    Uniform uniform{vp, mHistoryValid ? mPreviousViewProjection : vp, glm::inverse(projection),
        {std::clamp(mLastSettings.taaHistoryWeight, 0.0f, 0.98f), mHistoryValid ? 1.0f : 0.0f, float(extent.width), float(extent.height)},
        glm::inverse(vp), glm::inverse(mLastView)[3], mPreviousCameraPosition, checkpointWave,
        {reactive ? 1.f : 0.f, checkpointTiming.x, checkpointTiming.y, 0.f}};
    upload(allocator, frame.uniform, &uniform, sizeof(uniform));
    upload(allocator, frame.objects, objects.data(), objects.size() * sizeof(Object));
    upload(allocator, frame.bones, packedBones.data(), packedBones.size() * sizeof(glm::mat4));
    VkDescriptorBufferInfo buffers[]{{frame.uniform.buffer, 0, sizeof(Uniform)},
        {frame.objects.buffer, 0, frame.objectCapacity}, {frame.bones.buffer, 0, frame.boneCapacity}};
    std::vector<VkWriteDescriptorSet> writes;
    for (uint32_t i = 0; i < 3; ++i) {
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = frame.motionSet; w.dstBinding = i; w.descriptorCount = 1;
        w.descriptorType = i ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w.pBufferInfo = &buffers[i]; writes.push_back(w);
    }
    VkDescriptorImageInfo depthInfo{mDepthSampler.handle, depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = frame.motionSet; w.dstBinding = 3; w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w.pImageInfo = &depthInfo; writes.push_back(w);
    vkUpdateDescriptorSets(context.device, uint32_t(writes.size()), writes.data(), 0, nullptr);
    for (uint32_t history = 0; history < 2; ++history) {
        VkDescriptorImageInfo images[]{{mSampler.handle, color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {mSampler.handle, mHistory[history].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}, depthInfo,
            {mDepthSampler.handle, mMotion.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {mDepthSampler.handle, reactive ? reactive : color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        writes.clear();
        for (uint32_t i = 0; i < 6; ++i) {
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = frame.resolveSets[history]; write.dstBinding = i; write.descriptorCount = 1;
            write.descriptorType = i != 4 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            if (i != 4) write.pImageInfo = &images[i == 5 ? 4 : i]; else write.pBufferInfo = &buffers[0];
            writes.push_back(write);
        }
        vkUpdateDescriptorSets(context.device, uint32_t(writes.size()), writes.data(), 0, nullptr);
    }
    mPendingViewProjection = vp; mPendingBones = bones;
}
std::array<glm::mat4, 2> TemporalAntiAliasing::MotionReprojection() const {
    if (!mHistoryValid) return {glm::mat4(1.f), glm::mat4(1.f)};
    // Cancel the world translation before rounding to the GPU matrices.
    // Otherwise even a stationary camera far from the origin can report
    // non-jitter motion on the sky and pixels without a geometry vector.
    const auto worldFromClip = glm::inverse(glm::dmat4(mPendingViewProjection));
    const glm::dmat4 previous(mPreviousViewProjection);
    const auto currentCamera = glm::inverse(mLastView)[3];
    glm::dmat4 shiftToPreviousOrigin(1.0);
    shiftToPreviousOrigin[3] += glm::dvec4(mPreviousCameraPosition - currentCamera);
    return {glm::mat4(previous * worldFromClip),
        glm::mat4(previous * shiftToPreviousOrigin * worldFromClip)};
}

bool TemporalAntiAliasing::PrepareIndirect(Frame& frame, const TemporalGeometry& geometry) {
    if (!geometry.allocator || !geometry.maxDrawIndirectCount || frame.rigidCount < 16 || frame.rigidCount > UINT32_MAX)
        return false;
    // Keep submission order for coincident surfaces. Page-relative offsets
    // let different meshes share a single call; gl_InstanceIndex selects
    // the source object's record even when consecutive instances coalesce.
    mRuns.clear(); mCommands.clear(); mCommands.reserve(frame.rigidCount);
    for (size_t i = 0; i < frame.rigidCount; ++i) {
        const auto& draw = frame.draws[i];
        if (i && frame.draws[i - 1].mesh == draw.mesh) {
            ++mCommands.back().instanceCount;
            continue;
        }
        if (draw.mesh >= geometry.positions.size() || draw.mesh >= geometry.indices.size() ||
            draw.mesh >= geometry.meshes.size()) return false;
        const auto& vertex = geometry.positions[draw.mesh];
        const auto& index = geometry.indices[draw.mesh];
        if (vertex.offset % sizeof(glm::vec3) || index.offset % sizeof(uint32_t) ||
            vertex.offset / sizeof(glm::vec3) > INT32_MAX || index.offset / sizeof(uint32_t) > UINT32_MAX)
            return false;
        if (mRuns.empty() || mRuns.back().positions != vertex.buffer || mRuns.back().indices != index.buffer ||
            mRuns.back().count == geometry.maxDrawIndirectCount)
            mRuns.push_back({vertex.buffer, index.buffer, uint32_t(mCommands.size()), 0});
        mCommands.push_back({uint32_t(geometry.meshes[draw.mesh].indices.size()), 1,
            uint32_t(index.offset / sizeof(uint32_t)), int32_t(vertex.offset / sizeof(glm::vec3)), draw.object});
        ++mRuns.back().count;
    }
    const auto bytes = mCommands.size() * sizeof(VkDrawIndexedIndirectCommand);
    if (frame.indirectCapacity < bytes) {
        const auto capacity = std::max(bytes, frame.indirectCapacity * 2);
        try {
            frame.indirect = lut::create_buffer(*geometry.allocator, capacity, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
            frame.indirectCapacity = capacity;
        } catch (const lut::Error&) {
            return false; // Optional allocation. The direct path uses the same object buffer.
        }
    }
    upload(*geometry.allocator, frame.indirect, mCommands.data(), bytes);
    return true;
}

TemporalAntiAliasing::MotionRecording TemporalAntiAliasing::QueueMotion(size_t slot,
    const TemporalGeometry& geometry, uint32_t staticCalls) {
    if (!mEnabled || mRecorderUnavailable) return {};
    auto& frame = mFrames.at(slot);
    // CPU-built indirect commands scale with the visible list. GPU-culled
    // static geometry bypasses that list but still needs one replay per run.
    if (frame.portal || (frame.draws.size() < 1024 && staticCalls < 128)) return {};
    if (!frame.motionPool.handle) {
        VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        info.queueFamilyIndex = mGraphicsFamily;
        info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        VkCommandPool pool{};
        if (vkCreateCommandPool(mDevice, &info, nullptr, &pool) != VK_SUCCESS) {
            mRecorderUnavailable = true;
            return {};
        }
        frame.motionPool = lut::CommandPool(mDevice, pool);
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = pool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
        alloc.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(mDevice, &alloc, &frame.motionCommands) != VK_SUCCESS) {
            frame.motionPool = {};
            mRecorderUnavailable = true;
            return {};
        }
    }
    if (!mRecorder) mRecorder = std::make_unique<RenderWorker>();
    if (!mRecorder->TryStart()) {
        mRecorderUnavailable = true;
        return {};
    }
    return {frame.motionCommands, mRecorder->Dispatch([this, &frame, &geometry] {
        RecordSecondary(frame, geometry);
    })};
}

void TemporalAntiAliasing::RecordSecondary(Frame& frame, const TemporalGeometry& geometry) {
    // Each slot's existing frame fence protects its pool and indirect upload.
    // Only this worker records into the pool. Depth is sampled, not attached.
    check(vkResetCommandPool(mDevice, frame.motionPool.handle, 0), "reset motion command pool");
    VkCommandBufferInheritanceRenderingInfo rendering{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO};
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &temporalFormat;
    rendering.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkCommandBufferInheritanceInfo inheritance{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
    inheritance.pNext = &rendering;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT | VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    begin.pInheritanceInfo = &inheritance;
    check(vkBeginCommandBuffer(frame.motionCommands, &begin), "begin motion commands");
    DrawMotion(frame.motionCommands, frame, geometry);
    check(vkEndCommandBuffer(frame.motionCommands), "end motion commands");
}

void TemporalAntiAliasing::RecordMotion(VkCommandBuffer cmd, size_t slot, const TemporalGeometry& geometry,
    VkImage depth, FrameGraph* frameGraph, const char* viewName, MotionRecording* recording) {
    if (!mEnabled) return;
    FrameGraphCapture graph(frameGraph);
    using Access = FrameGraph::Access;
    const std::string prefix = viewName[0] ? std::string(viewName) + " / " : "";
    graph.Image(mMotion.image, prefix + "TAA motion vectors", mExtent);
    graph.Pass(prefix + "TAA motion vectors", "Temporal AA");
    graph.Use(depth, Access::Sample);
    graph.Use(mMotion.image, Access::Color);
    auto& frame = mFrames.at(slot);
    VkCommandBuffer secondary{};
    if (recording && recording->commands) {
        recording->ticket.Wait();
        if (recording->commands != frame.motionCommands) throw lut::Error("Motion recording belongs to another frame slot");
        secondary = std::exchange(recording->commands, VK_NULL_HANDLE);
    }
    barrier(cmd, mMotion.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    attachment.imageView = mMotion.view; attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo pass{VK_STRUCTURE_TYPE_RENDERING_INFO};
    if (secondary) pass.flags = VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT;
    const auto extent = ActiveExtent();
    pass.renderArea.extent = extent; pass.layerCount = pass.colorAttachmentCount = 1; pass.pColorAttachments = &attachment;
    vkCmdBeginRendering(cmd, &pass);
    if (secondary) vkCmdExecuteCommands(cmd, 1, &secondary);
    else DrawMotion(cmd, frame, geometry);
    vkCmdEndRendering(cmd);
    barrier(cmd, mMotion.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

void TemporalAntiAliasing::DrawMotion(VkCommandBuffer cmd, Frame& frame, const TemporalGeometry& geometry) {
    const bool indirect = PrepareIndirect(frame, geometry);
    const auto extent = ActiveExtent();
    const VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1};
    const VkRect2D scissor{{0, 0}, extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport); vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mMotionLayout.handle, 0, 1, &frame.motionSet, 0, nullptr);
    // Portal resolves share TemporalGeometry but use independent visibility.
    if (!frame.portal && geometry.drawStatic && SupportsStatic()) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mStaticMotionPipe.handle);
        geometry.drawStatic(cmd);
    }
    const VkDeviceSize zero = 0;
    if (frame.rigidCount) vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mMotionPipe.handle);
    if (indirect) {
        constexpr auto stride = sizeof(VkDrawIndexedIndirectCommand);
        for (const auto& run : mRuns) {
            vkCmdBindVertexBuffers(cmd, 0, 1, &run.positions, &zero);
            vkCmdBindIndexBuffer(cmd, run.indices, 0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexedIndirect(cmd, frame.indirect.buffer, run.first * stride, run.count, stride);
        }
    }
    for (size_t i = indirect ? frame.rigidCount : 0; i < frame.draws.size(); ++i) {
        const auto& draw = frame.draws[i];
        if (i == frame.rigidCount) vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mSkinnedMotionPipe.handle);
        if (draw.mesh >= geometry.positions.size() || draw.mesh >= geometry.indices.size() || draw.mesh >= geometry.meshes.size()) continue;
        vkCmdBindVertexBuffers(cmd, 0, 1, &geometry.positions[draw.mesh].buffer, &geometry.positions[draw.mesh].offset);
        if (draw.skinned) {
            const auto j = geometry.joints.find(draw.mesh), w = geometry.weights.find(draw.mesh);
            if (j == geometry.joints.end() || w == geometry.weights.end()) continue;
            vkCmdBindVertexBuffers(cmd, 1, 1, &j->second.buffer, &zero); vkCmdBindVertexBuffers(cmd, 2, 1, &w->second.buffer, &zero);
        }
        vkCmdBindIndexBuffer(cmd, geometry.indices[draw.mesh].buffer, geometry.indices[draw.mesh].offset, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, uint32_t(geometry.meshes[draw.mesh].indices.size()), 1, 0, 0, draw.object);
    }
}
void TemporalAntiAliasing::Resolve(VkCommandBuffer cmd, size_t slot, VkImage color, const TemporalGeometry& geometry,
    VkImage depth, FrameGraph* frameGraph, VkImage reactive, bool preserveCoverage, const char* viewName,
    bool motionAlreadyRecorded, MotionRecording* recording) {
    if (!mEnabled) return;
    if (!motionAlreadyRecorded) RecordMotion(cmd, slot, geometry, depth, frameGraph, viewName, recording);
    FrameGraphCapture graph(frameGraph);
    using Access = FrameGraph::Access;
    const std::string prefix = viewName[0] ? std::string(viewName) + " / " : "";
    graph.Image(mHistory[0].image, prefix + "TAA history A", mExtent, VK_FORMAT_R16G16B16A16_SFLOAT, 1, true);
    graph.Image(mHistory[1].image, prefix + "TAA history B", mExtent, VK_FORMAT_R16G16B16A16_SFLOAT, 1, true);
    auto& frame = mFrames.at(slot);
    VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo pass{VK_STRUCTURE_TYPE_RENDERING_INFO};
    const auto extent = ActiveExtent();
    pass.renderArea.extent = extent; pass.layerCount = pass.colorAttachmentCount = 1; pass.pColorAttachments = &attachment;
    const VkViewport viewport{0, 0, float(extent.width), float(extent.height), 0, 1};
    const VkRect2D scissor{{0, 0}, extent};
    for (uint32_t i = 0; i < 2; ++i) if (!mHistoryInitialized[i]) {
        graph.Pass(i == 0 ? prefix + "Initialize TAA history A" : prefix + "Initialize TAA history B", "Transfer");
        graph.Use(mHistory[i].image, Access::CopyDestination);
        barrier(cmd, mHistory[i].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        const VkClearColorValue clear{}; const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cmd, mHistory[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &range);
        barrier(cmd, mHistory[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        mHistoryInitialized[i] = true;
    }
    barrier(cmd, color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    const uint32_t write = 1 - mReadHistory;
    graph.Pass(prefix + "TAA history resolve", "Temporal AA");
    for (const auto input : {color, depth, mMotion.image, mHistory[mReadHistory].image}) graph.Use(input, Access::Sample);
    graph.Use(mHistory[write].image, Access::Color);
    if (reactive) {
        graph.Use(reactive, Access::Sample);
        barrier(cmd, reactive, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    barrier(cmd, mHistory[write].image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    attachment.imageView = mHistory[write].view; attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    vkCmdBeginRendering(cmd, &pass);
    vkCmdSetViewport(cmd, 0, 1, &viewport); vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mResolvePipe.handle);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mResolveLayout.handle, 0, 1, &frame.resolveSets[mReadHistory], 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0); vkCmdEndRendering(cmd);
    if (preserveCoverage) {
        // History alpha stores linear depth. Copy RGB through a write mask so
        // the HDR scene keeps its original geometry/editor-background coverage.
        barrier(cmd, mHistory[write].image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        barrier(cmd, color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        graph.Pass(prefix + "TAA write HDR color", "HDR temporal AA");
        graph.Use(mHistory[write].image, Access::Sample); graph.Use(color, Access::LoadColor);
        // The input color view is retained per frame alongside its descriptors.
        attachment.imageView = frame.colorView; attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        vkCmdBeginRendering(cmd, &pass); vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mCopyPipe.handle);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, mResolveLayout.handle, 0, 1, &frame.resolveSets[write], 0, nullptr);
        vkCmdDraw(cmd, 3, 1, 0, 0); vkCmdEndRendering(cmd);
    } else {
        barrier(cmd, mHistory[write].image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        barrier(cmd, color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageCopy copy{}; copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        graph.Pass(prefix + "TAA copy to composite", "Transfer");
        graph.Use(mHistory[write].image, Access::CopySource); graph.Use(color, Access::CopyDestination);
        copy.extent = {extent.width, extent.height, 1};
        vkCmdCopyImage(cmd, mHistory[write].image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, color, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        barrier(cmd, mHistory[write].image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        barrier(cmd, color, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    }
    if (reactive) barrier(cmd, reactive, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
}
void TemporalAntiAliasing::Submitted() {
    if (!mEnabled) return;
    mReadHistory = 1 - mReadHistory; mHistoryValid = true; ++mFrameNumber;
    std::swap(mPreviousObjects, mPendingObjects); mPreviousBones.swap(mPendingBones);
    mPreviousViewProjection = mPendingViewProjection;
    mPreviousCameraPosition = glm::inverse(mLastView)[3];
}
} // namespace engine
