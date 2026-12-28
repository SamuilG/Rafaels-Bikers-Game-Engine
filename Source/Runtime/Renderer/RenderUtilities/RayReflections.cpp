#include "RayReflections.hpp"
#include "DdgiRenderer.hpp"
#include "FullscreenEffectPipeline.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/synch.hpp"
#include "../../Rhi/vkbuffer.hpp"
#include "../../Scene/RenderBatch.hpp"
#include "../../Scene/model_loader/engine_model.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace engine {
namespace {
constexpr auto kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr auto kMetadata = VK_FORMAT_R32G32_UINT;
constexpr auto kImage = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
constexpr auto kBuffer = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto kAs = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
constexpr std::array kTypes{kAs, kBuffer, kImage, kImage, kBuffer, kBuffer,
    kImage, kImage, kImage, kImage, kImage, kImage, kImage, kImage, kImage, kImage};
constexpr uint32_t kLegacyBindings = 11;
constexpr VkImageSubresourceRange kColor{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

void Check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) throw lut::Error("Reflections {} failed ({})", what, int(result));
}

struct Constants {
    glm::mat4 transform; // inverse VP for trace, previous jittered VP for filtering
    glm::vec4 trace; // maximum roughness, distance, strength, pixel step
    glm::uvec4 mode; // hybrid, debug, flags, sequence
    glm::vec4 filter; // mirror threshold, spatial blend, history cap, max texture extent
    // Only the filter needs eyeDelta. Reuse the tail for the alpha table
    // during trace, keeping the Vulkan 128-byte push-constant limit.
    glm::vec4 eyeDelta;
};
static_assert(sizeof(Constants) == 128);

struct History {
    lut::ImageWithView color, metadata;
};

struct Targets {
    VkExtent2D size{}, traceSize{};
    lut::ImageWithView screen, radiance;
    lut::ImageWithView metadata;
    History history[2];
};
struct Materials {
    lut::Buffer entries, texels;
    std::vector<VkDescriptorImageInfo> textures;
    uint32_t textureCount{};
    bool indexing{}, cutouts{};
};
struct Slot {
    VkDescriptorSet set{}, probes{};
    std::shared_ptr<Targets> targets;
    std::shared_ptr<Materials> materials;
    std::weak_ptr<Materials> boundTextures;
};

template<class T>
lut::Buffer Upload(const lut::Allocator& allocator, const std::vector<T>& values, VkDeviceSize limit) {
    const auto size = values.size() * sizeof(T);
    if (!size || size > limit) throw lut::Error("Reflection material table exceeds storage buffer limit");
    auto result = lut::create_buffer(allocator, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
    Check(vmaCopyMemoryToAllocation(allocator.allocator, values.data(), result.allocation, 0, size), "upload");
    return result;
}

// The probe shader still uses the 48-byte prefix and its own compact table.
// Extra fields are only uploaded for the two opt-in reflection paths.
struct alignas(16) HitMaterial {
    DdgiMaterial surface{};
    VkDeviceAddress normals{};
    float normalScale{}, alphaCutoff{};
    glm::uvec4 maps{}; // one-based indices, zero means no texture
    glm::vec4 dielectric{.04f, .04f, .04f, 1.f};
};
static_assert(sizeof(HitMaterial) == 96 && offsetof(HitMaterial, maps) == 64);

std::shared_ptr<Materials> PrepareMaterials(const lut::Allocator& allocator, VkDeviceSize limit,
    const RayQueryScene::Inputs& rays, std::span<const RayQueryGeometry> geometry, const EngineModel& model,
    std::span<const DdgiTexture> textures, const RayReflections::Inputs& inputs,
    const ReflectionSettings& settings, uint32_t textureBudget) {
    auto result = std::make_shared<Materials>();
    const auto data = BuildDdgiMaterials(rays.batches, geometry, model, textures);
    result->texels = Upload(allocator, data.texels, limit);
    if (settings.technique == ReflectionTechnique::Legacy) {
        result->entries = Upload(allocator, data.materials, limit);
        return result;
    }
    const bool request = textureBudget && settings.material != ReflectionMaterial::Proxy;
    std::vector<uint32_t> slots(request ? inputs.textures.size() : 0);
    auto map = [&](int index) -> uint32_t {
        if (index < 0 || size_t(index) >= slots.size() || !inputs.textures[index].handle) return 0;
        if (!slots[index]) {
            slots[index] = ++result->textureCount;
            if (slots[index] <= textureBudget)
                result->textures.push_back({{}, inputs.textures[index].handle, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
        }
        return slots[index];
    };
    std::vector<HitMaterial> hits(rays.batches.size());
    for (size_t i = 0; i < hits.size(); ++i) {
        const auto& batch = *rays.batches[i];
        auto& hit = hits[i];
        hit.surface = data.materials[i];
        hit.normals = geometry[batch.meshIndex].normals;
        if (batch.materialIndex >= model.materials.size()) continue;
        const auto& source = model.materials[batch.materialIndex];
        const auto& edit = batch.materialInstance;
        const auto m = edit && edit->Valid() ? *edit : MakeMaterialInstance(source);
        const float f = (m.properties.ior - 1.f) / (m.properties.ior + 1.f);
        hit.dielectric = glm::vec4(glm::min(m.properties.specularColorFactor * (f * f), glm::vec3(1.f)),
            m.properties.specularFactor);
        if (!hit.surface.texcoords || !request) continue;
        hit.normalScale = m.properties.normalScale;
        hit.maps = {map(source.baseColorTexture), map(source.metalRoughTexture),
            map(source.emissiveTexture), settings.normalMaps ? map(source.normalTexture) : 0u};
        if (source.alphaMaskTexture >= 0 && hit.maps.x) {
            hit.alphaCutoff = source.alphaCutoff / std::max(m.baseColorFactor.a, 0.00001f);
            result->cutouts |= hit.alphaCutoff > 0.f;
        }
    }
    // All descriptors are valid, even on drivers without partially-bound sets.
    // The in-flight slot retains the table until its fence retires. Model asset
    // retirement already protects the source raster views across submissions.
    result->indexing = request && result->textureCount <= textureBudget;
    if (result->indexing) {
        // Entirely untextured scenes can use the smaller shader as well.
        if (result->textureCount)
            result->textures.resize(textureBudget, {{}, inputs.dummyTexture, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
    } else {
        result->textures.clear();
        result->textureCount = 0;
        result->cutouts = false;
    }
    result->entries = Upload(allocator, hits, limit);
    return result;
}

void Publish(VkCommandBuffer cmd, VkImage image) {
    lut::image_barrier(cmd, image, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, kColor);
}
void BeginTarget(VkCommandBuffer cmd, VkImage image) {
    // The preceding frame can still be sampling this scratch target.
    lut::image_barrier(cmd, image, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, kColor);
}
} // namespace

struct RayReflections::Impl {
    VkDevice device{};
    lut::DescriptorSetLayout setLayout, probeSetLayout;
    lut::PipelineLayout layout, probeLayout;
    lut::Pipeline trace, resolve, probeTrace, filteredResolve, filter, stabilizedFilter, spatial;
    lut::Pipeline quality[2][2]; // probe lighting, indexed textures
    lut::Sampler sampler;
    lut::DescriptorPool pool;
    std::vector<Slot> slots;
    std::shared_ptr<Targets> targets;
    std::shared_ptr<Materials> materials;
    VkDeviceSize limit{};
    uint32_t textureBudget{}, sequence{}, writeIndex{};
    bool qualitySupported{}, historyValid{}, recorded{}, skinned{};
    glm::uvec4 movedRigidHits{};
    VkDeviceAddress cutouts{};
    glm::mat4 previousVP{1.f}, pendingVP{1.f};
    glm::vec3 previousEye{}, pendingEye{};
    ReflectionSettings settings;
    Inputs inputs{};
    VkDescriptorSet set{}, probeSet{};

    Impl(const lut::VulkanWindow& window, VkDescriptorSetLayout sceneLayout, uint32_t count)
        : device(window.device) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(window.physicalDevice, &props);
        limit = props.limits.maxStorageBufferRange;
        VkPhysicalDeviceVulkan12Features vk12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &vk12};
        vkGetPhysicalDeviceFeatures2(window.physicalDevice, &supported);
        const auto& limits = props.limits;
        const uint32_t available = std::min({limits.maxPerStageDescriptorSampledImages,
            limits.maxDescriptorSetSampledImages, limits.maxPerStageResources});
        // Set zero contributes the scene and its four maps. Reserve space
        // for every trace, filter and optional DDGI resource in the layout.
        VkFormatProperties guide{};
        vkGetPhysicalDeviceFormatProperties(window.physicalDevice, kMetadata, &guide);
        constexpr auto required = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        // Keep the original, smaller set usable even on a device at the
        // Vulkan floor of 16 sampled images per stage (motion is the 17th).
        qualitySupported = available >= 17 && (guide.optimalTilingFeatures & required) == required;
        if (qualitySupported && vk12.shaderSampledImageArrayNonUniformIndexing && vk12.runtimeDescriptorArray &&
            std::min(limits.maxPerStageDescriptorSamplers, limits.maxDescriptorSetSamplers) >= 17 && available > 32)
            textureBudget = std::min(available - 32u, 1024u);
        std::array<VkDescriptorSetLayoutBinding, kTypes.size() + 3> bindings{};
        for (uint32_t i = 0; i < kTypes.size(); ++i)
            bindings[i] = {i, kTypes[i], 1, VK_SHADER_STAGE_FRAGMENT_BIT};
        bindings[16] = {16, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT};
        bindings[17] = {17, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT};
        bindings[18] = {18, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, textureBudget, VK_SHADER_STAGE_FRAGMENT_BIT};
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = qualitySupported ?
            uint32_t(textureBudget ? bindings.size() : kTypes.size() + 1) : kLegacyBindings;
        info.pBindings = bindings.data();
        VkDescriptorSetLayout ds{};
        Check(vkCreateDescriptorSetLayout(device, &info, nullptr, &ds), "set layout");
        setLayout = lut::DescriptorSetLayout(device, ds);
        const VkDescriptorSetLayout sets[]{sceneLayout, ds};
        const VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Constants)};
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pl.setLayoutCount = 2;
        pl.pSetLayouts = sets;
        pl.pushConstantRangeCount = 1;
        pl.pPushConstantRanges = &range;
        VkPipelineLayout handle{};
        Check(vkCreatePipelineLayout(device, &pl, nullptr, &handle), "layout");
        layout = lut::PipelineLayout(device, handle);
        trace = CreateFullscreenEffectPipeline(window, handle, "Assets/Shaders/spirv/reflection_trace.frag.spv", kFormat);
        resolve = CreateFullscreenEffectPipeline(window, handle, "Assets/Shaders/spirv/reflection_resolve.frag.spv", kFormat);
        VkSamplerCreateInfo sm{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sm.addressModeU = sm.addressModeV = sm.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkSampler nearest{};
        Check(vkCreateSampler(device, &sm, nullptr, &nearest), "sampler");
        sampler = lut::Sampler(device, nearest);
        const VkDescriptorPoolSize sizes[]{{kAs, count}, {kBuffer, count * 5}, {kImage, count * 12},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, count}, {VK_DESCRIPTOR_TYPE_SAMPLER, count},
            {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, count * (textureBudget + 1)}};
        VkDescriptorPoolCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        create.maxSets = count * 2;
        create.poolSizeCount = uint32_t(std::size(sizes));
        create.pPoolSizes = sizes;
        VkDescriptorPool raw{};
        Check(vkCreateDescriptorPool(device, &create, nullptr, &raw), "pool");
        pool = lut::DescriptorPool(device, raw);
        slots.resize(count);
        for (auto& frame : slots) frame.set = lut::alloc_desc_set(window, raw, ds);
    }

    bool Advanced() const { return settings.technique != ReflectionTechnique::Legacy; }
    bool Textured() const { return !materials->textures.empty(); }
    VkPipeline TracePipeline() const {
        if (Advanced()) return quality[probeSet != VK_NULL_HANDLE][Textured()].handle;
        return probeSet ? probeTrace.handle : trace.handle;
    }

    void PrepareQuality(const lut::VulkanWindow& window) {
        const bool probes = probeSet != VK_NULL_HANDLE;
        auto& pipeline = quality[probes][Textured()];
        if (!pipeline.handle) {
            const char* path = Textured()
                ? (probes ? "Assets/Shaders/spirv/reflection_textured_ddgi.frag.spv"
                          : "Assets/Shaders/spirv/reflection_textured.frag.spv")
                : (probes ? "Assets/Shaders/spirv/reflection_quality_ddgi.frag.spv"
                          : "Assets/Shaders/spirv/reflection_quality.frag.spv");
            pipeline = CreateFullscreenEffectPipeline(window, probes ? probeLayout.handle : layout.handle,
                path, kFormat, 15, 2, VK_FORMAT_UNDEFINED, nullptr, kMetadata);
        }
        auto& temporal = settings.Stabilized() ? stabilizedFilter : filter;
        if (!temporal.handle)
            temporal = CreateFullscreenEffectPipeline(window, layout.handle, settings.Stabilized() ?
                "Assets/Shaders/spirv/reflection_filter_stable.frag.spv" : "Assets/Shaders/spirv/reflection_filter.frag.spv",
                kFormat, 15, 2, VK_FORMAT_UNDEFINED, nullptr, kMetadata);
        if (!filteredResolve.handle)
            filteredResolve = CreateFullscreenEffectPipeline(window, layout.handle,
                "Assets/Shaders/spirv/reflection_filtered.frag.spv", kFormat);
        if (!spatial.handle && settings.Glossy() && settings.spatial)
            spatial = CreateFullscreenEffectPipeline(window, layout.handle,
                "Assets/Shaders/spirv/reflection_spatial.frag.spv", kFormat);
    }

    // Only the DDGI variant needs these bindings. Avoid exposing the rest of
    // the probe update set (including its render targets) to the ray shader.
    void BindProbes(const lut::VulkanWindow& window, VkDescriptorSetLayout sceneLayout,
                    Slot& frame, const DdgiRenderer& ddgi) {
        constexpr VkDescriptorSetLayoutBinding bindings[]{
            {3, kBuffer, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
            {6, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
            {17, kBuffer, 1, VK_SHADER_STAGE_FRAGMENT_BIT}};
        if (!probeTrace.handle) {
            VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            info.bindingCount = uint32_t(std::size(bindings));
            info.pBindings = bindings;
            VkDescriptorSetLayout ds{};
            Check(vkCreateDescriptorSetLayout(window.device, &info, nullptr, &ds), "probe bindings");
            probeSetLayout = lut::DescriptorSetLayout(window.device, ds);
            const VkDescriptorSetLayout sets[]{sceneLayout, setLayout.handle, ds};
            const VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Constants)};
            VkPipelineLayoutCreateInfo create{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            create.setLayoutCount = uint32_t(std::size(sets));
            create.pSetLayouts = sets;
            create.pushConstantRangeCount = 1;
            create.pPushConstantRanges = &range;
            VkPipelineLayout handle{};
            Check(vkCreatePipelineLayout(window.device, &create, nullptr, &handle), "probe layout");
            probeLayout = lut::PipelineLayout(window.device, handle);
            probeTrace = CreateFullscreenEffectPipeline(window, handle,
                "Assets/Shaders/spirv/reflection_ddgi.frag.spv", kFormat);
        }
        if (!frame.probes) frame.probes = lut::alloc_desc_set(window, pool.handle, probeSetLayout.handle);
        probeSet = frame.probes;
        const auto buffers = ddgi.ReflectionProbes();
        std::array<VkWriteDescriptorSet, std::size(bindings)> writes{};
        for (size_t i = 0; i < writes.size(); ++i)
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, probeSet, bindings[i].binding,
                0, 1, bindings[i].descriptorType, nullptr, &buffers[i], nullptr};
        vkUpdateDescriptorSets(window.device, uint32_t(writes.size()), writes.data(), 0, nullptr);
    }

    void Bind(const RayQueryScene::Inputs& rays, Slot& frame) const {
        VkWriteDescriptorSetAccelerationStructureKHR top{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
        top.accelerationStructureCount = 1;
        top.pAccelerationStructures = &rays.world;
        const VkDescriptorBufferInfo buffers[]{{rays.meshes, 0, VK_WHOLE_SIZE},
            {materials->entries.buffer, 0, VK_WHOLE_SIZE}, {materials->texels.buffer, 0, VK_WHOLE_SIZE}};
        const auto& prev = targets->history[writeIndex ^ 1u];
        const auto& dst = targets->history[writeIndex];
        const VkImageView views[]{inputs.depth.view, inputs.normal.view, inputs.albedo.view,
            inputs.emission.view, inputs.material.view, targets->screen.view ? targets->screen.view : inputs.normal.view,
            targets->radiance.view, targets->metadata.view,
            historyValid ? prev.color.view : targets->radiance.view,
            historyValid ? prev.metadata.view : targets->metadata.view,
            dst.color.view, dst.metadata.view};
        std::array<VkDescriptorImageInfo, std::size(views)> images{};
        std::array<VkWriteDescriptorSet, kTypes.size() + 2> writes{};
        uint32_t count = Advanced() ? uint32_t(kTypes.size()) : kLegacyBindings;
        uint32_t image = 0, buffer = 0;
        for (uint32_t i = 0; i < count; ++i) {
            auto& w = writes[i];
            w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstBinding = i;
            w.dstSet = set;
            w.descriptorCount = 1;
            w.descriptorType = kTypes[i];
            if (kTypes[i] == kAs) w.pNext = &top;
            else if (kTypes[i] == kBuffer) w.pBufferInfo = &buffers[buffer++];
            else {
                images[image] = {sampler.handle, views[image], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                w.pImageInfo = &images[image++];
            }
        }
        const VkDescriptorImageInfo textureSampler{inputs.textureSampler};
        if (Textured() && frame.boundTextures.lock() != materials) {
            writes[count++] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 17, 0, 1,
                VK_DESCRIPTOR_TYPE_SAMPLER, &textureSampler};
            writes[count++] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 18, 0, textureBudget,
                VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, materials->textures.data()};
            frame.boundTextures = materials;
        }
        vkUpdateDescriptorSets(device, count, writes.data(), 0, nullptr);
    }
};

RayReflections::RayReflections() = default;
RayReflections::~RayReflections() = default;
void RayReflections::Shutdown() { mImpl.reset(); }
void RayReflections::Invalidate() {
    if (!mImpl) return;
    ResetHistory();
    mImpl->materials.reset();
    mImpl->targets.reset();
}

void RayReflections::ResetHistory() {
    if (!mImpl) return;
    mImpl->sequence = 0;
    mImpl->historyValid = mImpl->recorded = false;
}

void RayReflections::Submitted() {
    if (!mImpl->recorded) {
        ResetHistory();
        return;
    }
    mImpl->previousVP = mImpl->pendingVP;
    mImpl->previousEye = mImpl->pendingEye;
    if (mImpl->settings.temporal) mImpl->writeIndex ^= 1u;
    mImpl->historyValid = mImpl->settings.temporal;
    mImpl->recorded = false;
    ++mImpl->sequence;
}

bool RayReflections::Prepare(const lut::VulkanWindow& window, const lut::Allocator& allocator, size_t slot,
    size_t frameCount, const RayQueryScene* scene, const ReflectionSettings& settings, VkDescriptorSetLayout sceneLayout,
    VkExtent2D size, Inputs inputs, std::span<const RayQueryGeometry> geometry, const EngineModel& model,
    std::span<const DdgiTexture> textures, ReflectionStatus& status) {
    status = {};
    // Recycle references only after this slot's fence has signalled.
    if (mImpl && slot < mImpl->slots.size()) {
        mImpl->slots[slot].materials.reset();
        mImpl->slots[slot].targets.reset();
    }
    if (!scene || !size.width || !size.height) {
        Invalidate();
        return false;
    }
    try {
        if (!mImpl || frameCount != mImpl->slots.size())
            mImpl = std::make_unique<Impl>(window, sceneLayout, uint32_t(frameCount));
        auto& state = *mImpl;
        auto& frame = state.slots.at(slot);
        // Contact shadows can request animation even when reflections must
        // keep their rigid material table and original history.
        const auto rays = settings.skinned ? scene->SurfaceInputs() : scene->LightingInputs();
        if (rays.batches.empty()) {
            Invalidate();
            return false;
        }
        const bool advanced = settings.technique != ReflectionTechnique::Legacy;
        if (advanced && !state.qualitySupported)
            throw lut::Error("RT filtering requires RG32UI render targets and 17 sampled images. Try Legacy.");
        if (bool(state.cutouts) != bool(rays.cutouts)) ResetHistory();
        state.cutouts = rays.cutouts;
        if (state.settings != settings || inputs.ddgi != state.inputs.ddgi || rays.layoutChanged || rays.materialsChanged)
            ResetHistory();
        if (!state.materials || rays.layoutChanged || rays.materialsChanged || advanced != state.Advanced() ||
            settings.skinned != state.settings.skinned || settings.normalMaps != state.settings.normalMaps ||
            settings.material != state.settings.material) {
            state.materials = PrepareMaterials(allocator, state.limit, rays, geometry, model,
                textures, inputs, settings, state.textureBudget);
        }
        if (!state.targets || state.targets->size.width != size.width || state.targets->size.height != size.height ||
            settings.halfResolution != state.settings.halfResolution || settings.mode != state.settings.mode ||
            advanced != state.Advanced() || (advanced && settings.temporal != state.settings.temporal)) {
            ResetHistory();
            state.writeIndex = 0;
            auto next = std::make_shared<Targets>();
            next->size = size;
            next->traceSize = settings.halfResolution ? VkExtent2D{(size.width+1)/2, (size.height+1)/2} : size;
            next->radiance = create_offscreen_buffer(window, allocator, next->traceSize);
            if (advanced) {
                next->metadata = create_offscreen_buffer(window, allocator, next->traceSize, 0, kMetadata);
                for (int i = 0; i < (settings.temporal ? 2 : 1); ++i) {
                    auto& history = next->history[i];
                    history.color = create_offscreen_buffer(window, allocator, next->traceSize);
                    history.metadata = create_offscreen_buffer(window, allocator, next->traceSize, 0, kMetadata);
                }
            }
            if (settings.mode == ReflectionMode::Hybrid)
                next->screen = create_offscreen_buffer(window, allocator, size);
            state.targets = std::move(next);
        }
        state.inputs = inputs;
        state.settings = settings;
        state.skinned = rays.skinnedCount != 0;
        state.movedRigidHits = rays.movedRigidHits;
        frame.targets = state.targets;
        frame.materials = state.materials;
        state.set = frame.set;
        state.Bind(rays, frame);
        state.probeSet = VK_NULL_HANDLE;
        if (inputs.ddgi) state.BindProbes(window, sceneLayout, frame, *inputs.ddgi);
        if (advanced) {
            state.PrepareQuality(window);
            status.textured = state.materials->indexing;
            status.textureCount = state.materials->textureCount;
            const auto extent = state.targets->traceSize;
            status.filterBytes = uint64_t(extent.width) * extent.height * (settings.temporal ? 40u : 24u);
        }
        status.active = true;
    } catch (const std::exception& e) {
        Invalidate();
        status.message = std::string("Using SSR. ") + e.what();
    }
    return status.active;
}

bool RayReflections::Hybrid() const { return mImpl->settings.mode == ReflectionMode::Hybrid; }
bool RayReflections::UsesMotion() const { return mImpl->Advanced() && mImpl->settings.temporal && !Diagnostic(); }
std::array<float, 6> RayReflections::ScreenParameters() const {
    const auto& s = mImpl->settings;
    if (!mImpl->Advanced()) return {.05f, 128.f, .3f, -100.f, .45f, 1.f};
    return {.05f, float(s.hybridSteps), .3f, -100.f, std::min(.45f, s.maxRoughness),
        s.Glossy() ? s.mirrorRoughness : 1.f};
}
bool RayReflections::Diagnostic() const { return mImpl->settings.debug != ReflectionDebug::Off; }

ImageAndView RayReflections::ScreenTarget(FrameGraphCapture& graph) const {
    const auto& t = *mImpl->targets;
    graph.Image(t.screen.image, "SSR hit radiance", t.size);
    return {t.screen.image, t.screen.view};
}

void RayReflections::Record(VkCommandBuffer cmd, VkDescriptorSet scene, const glm::mat4& viewProjection,
    glm::vec3 eye, const ImageAndView& motion, const ImageAndView& output, FrameGraphCapture& graph) const {
    auto& state = *mImpl;
    const auto& t = *state.targets;
    const auto& s = state.settings;
    if (state.Advanced()) {
        // Whether the main view actually generates velocity is decided after
        // asynchronous ray preparation. Update only this fenced slot, before
        // the first bind. A no-motion frame must never sample a stale image.
        const VkDescriptorImageInfo velocity{{}, motion.view ? motion.view : state.inputs.normal.view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, state.set, 16,
            0, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &velocity};
        vkUpdateDescriptorSets(state.device, 1, &write, 0, nullptr);
    }
    const bool combined = s.debug == ReflectionDebug::Off || s.debug == ReflectionDebug::Combined;
    const bool refine = s.Glossy() && s.spatial && s.spatialStrength > 0.f &&
        s.maxRoughness > s.mirrorRoughness && (combined || s.debug == ReflectionDebug::Filtered);
    // Raw/filtered and source diagnostics remain ray-only or source separated.
    const uint32_t transition = s.Stabilized() && s.temporal && combined && Hybrid() ?
        uint32_t(std::clamp(s.screenStability, 0.f, 1.f) * 255.f + .5f) : 0u;
    const uint32_t flags = (s.Glossy() ? 1u : 0u) | (s.Stabilized() ? 4u : 0u) | (transition << 8u) |
        (state.historyValid ? 2u : 0u) | (state.skinned ? 64u : 0u) |
        (!state.cutouts && s.alphaTest && state.materials->cutouts ? 8u : 0u) | (refine ? 16u : 0u) | (motion.view ? 32u : 0u);
    constexpr float levels[]{16.f, 128.f, 512.f, 65536.f};
    Constants pc{glm::inverse(viewProjection), {s.maxRoughness, s.maxDistance, s.strength, s.halfResolution ? 2.f : 1.f},
        {Hybrid() ? 1u : 0u, uint32_t(s.debug), flags, state.sequence},
        {s.mirrorRoughness, s.spatial ? s.spatialStrength : 0.f, float(s.HistoryLimit()), levels[size_t(s.material)]}};
    std::memcpy(&pc.eyeDelta, &state.cutouts, sizeof(state.cutouts));
    const VkDescriptorSet sets[]{scene, state.set, state.probeSet};
    auto draw = [&](VkPipeline pipe, VkExtent2D extent, VkImageView target,
                    VkImageView metadata = VK_NULL_HANDLE, bool probes = false) {
        const auto layout = probes ? state.probeLayout.handle : state.layout.handle;
        graph.Viewport(extent);
        VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        color.imageView = target;
        color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingAttachmentInfo colors[]{color, color};
        colors[1].imageView = metadata;
        VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
        info.renderArea.extent = extent;
        info.layerCount = 1;
        info.colorAttachmentCount = metadata ? 2 : 1;
        info.pColorAttachments = colors;
        vkCmdBeginRendering(cmd, &info);
        const VkViewport viewport{0,0,float(extent.width),float(extent.height),0,1};
        const VkRect2D rect{{0,0}, extent};
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &rect);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, probes ? 3 : 2, sets, 0, nullptr);
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdEndRendering(cmd);
    };
    using Access = FrameGraph::Access;
    auto markReceivers = [&] {
        for (auto image : {state.inputs.depth, state.inputs.normal, state.inputs.material})
            graph.Use(image.image, Access::Sample);
        if (Hybrid()) graph.Use(t.screen.image, Access::Sample);
    };
    graph.Image(t.radiance.image, "Ray hit radiance and distance", t.traceSize);
    graph.Pass("RT reflections trace", "Reflections");
    markReceivers();
    graph.Use(t.radiance.image, Access::Color);
    BeginTarget(cmd, t.radiance.image);
    if (state.Advanced()) {
        graph.Image(t.metadata.image, "RT sample geometry", t.traceSize, kMetadata);
        graph.Use(t.metadata.image, Access::Color);
        BeginTarget(cmd, t.metadata.image);
    }
    draw(state.TracePipeline(), t.traceSize, t.radiance.view, t.metadata.view, state.probeSet != VK_NULL_HANDLE);
    Publish(cmd, t.radiance.image);
    const auto& dst = t.history[state.writeIndex];
    if (state.Advanced()) {
        Publish(cmd, t.metadata.image);
        const auto& prev = t.history[state.writeIndex ^ 1u];
        graph.Image(dst.color.image, "RT filtered radiance", t.traceSize);
        graph.Image(dst.metadata.image, "RT filtered geometry", t.traceSize, kMetadata);
        graph.Pass("RT reflections filter", "Reflections");
        graph.Use(state.inputs.depth.image, Access::Sample);
        if (transition) graph.Use(t.screen.image, Access::Sample);
        if (motion.image) graph.Use(motion.image, Access::Sample);
        graph.Use(t.radiance.image, Access::Sample);
        graph.Use(t.metadata.image, Access::Sample);
        if (state.historyValid) {
            graph.Image(prev.color.image, "RT history radiance", t.traceSize, kFormat, 1, true);
            graph.Image(prev.metadata.image, "RT history geometry", t.traceSize, kMetadata, 1, true);
            graph.Use(prev.color.image, Access::Sample);
            graph.Use(prev.metadata.image, Access::Sample);
        }
        graph.Use(dst.color.image, Access::Color);
        graph.Use(dst.metadata.image, Access::Color);
        BeginTarget(cmd, dst.color.image);
        BeginTarget(cmd, dst.metadata.image);
        state.pendingEye = eye;
        // The trace's material LOD and cutout address are free for the filter.
        pc.eyeDelta = glm::vec4(state.previousEye - state.pendingEye, s.motionResponse);
        pc.filter.w = s.historySigma;
        pc.transform = state.previousVP;
        // Reprojection uses eye-relative vectors (w=0). The three matrix
        // columns leave 16 bytes for a moved-instance mask in the same
        // push-constant range.
        if (s.Stabilized()) std::memcpy(&pc.transform[3], &state.movedRigidHits, sizeof(glm::uvec4));
        draw(s.Stabilized() ? state.stabilizedFilter.handle : state.filter.handle,
            t.traceSize, dst.color.view, dst.metadata.view);
        Publish(cmd, dst.color.image);
        Publish(cmd, dst.metadata.image);
        state.pendingVP = viewProjection;
        state.recorded = true;
        if (refine) {
            // The raw image has no remaining readers. Reuse it for the
            // second spatial scale without allocating a fifth filter image.
            graph.Pass("RT reflections spatial", "Reflections");
            graph.Use(state.inputs.depth.image, Access::Sample);
            graph.Use(dst.color.image, Access::Sample);
            graph.Use(dst.metadata.image, Access::Sample);
            graph.Use(t.radiance.image, Access::Color);
            BeginTarget(cmd, t.radiance.image);
            draw(state.spatial.handle, t.traceSize, t.radiance.view);
            Publish(cmd, t.radiance.image);
        }
    }
    graph.Pass("RT reflections resolve", "Reflections");
    markReceivers();
    graph.Use(state.inputs.albedo.image, Access::Sample);
    graph.Use(state.inputs.emission.image, Access::Sample);
    if (state.Advanced()) {
        graph.Use(refine ? t.radiance.image : dst.color.image, Access::Sample);
        graph.Use(dst.metadata.image, Access::Sample);
        if (s.debug == ReflectionDebug::Raw) graph.Use(t.radiance.image, Access::Sample);
    } else {
        graph.Use(t.radiance.image, Access::Sample);
    }
    graph.Use(output.image, Access::Color);
    BeginTarget(cmd, output.image);
    draw(state.Advanced() ? state.filteredResolve.handle : state.resolve.handle, t.size, output.view);
    Publish(cmd, output.image);
}
} // namespace engine
