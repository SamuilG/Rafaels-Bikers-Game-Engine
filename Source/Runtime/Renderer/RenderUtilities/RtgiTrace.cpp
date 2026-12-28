#include "RtgiTrace.hpp"
#include "FullscreenEffectPipeline.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/vkbuffer.hpp"
#include <algorithm>
#include <array>
#include <vector>

namespace engine {
namespace {
constexpr auto kImage = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
constexpr auto kStorage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto kWorld = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
constexpr std::array types{kImage, kImage, kImage, kStorage, kStorage, kStorage, kWorld};
void Check(VkResult result, const char* name) {
    if (result != VK_SUCCESS) throw lut::Error("RTGI {} failed ({})", name, int(result));
}

template<class T>
lut::Buffer Upload(const lut::Allocator& allocator, const std::vector<T>& items, VkDeviceSize limit) {
    const auto size = items.size() * sizeof(T);
    if (!size || size > limit) throw lut::Error("RTGI material table outside device limits");
    auto data = lut::create_buffer(allocator, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
    Check(vmaCopyMemoryToAllocation(allocator.allocator, items.data(), data.allocation, 0, size), "upload");
    return data;
}
struct Materials { lut::Buffer entries, texels; };
struct Slot {
    VkDescriptorSet set{};
    std::shared_ptr<const Materials> retained;
};
}

struct RtgiTrace::Impl {
    lut::DescriptorSetLayout setLayout;
    lut::PipelineLayout layout;
    lut::Pipeline pipeline;
    lut::Sampler sampler;
    lut::DescriptorPool pool;
    std::vector<Slot> slots;
    std::shared_ptr<const Materials> materials;
    VkDeviceSize limit{};
    bool reset{};
    Dispatch dispatch{};

    Impl(const lut::VulkanWindow& window, VkDescriptorSetLayout sceneLayout, uint32_t count) : slots(count) {
        const auto device = window.device;
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(window.physicalDevice, &props);
        limit = props.limits.maxStorageBufferRange;
        std::array<VkDescriptorSetLayoutBinding, types.size()> bindings{};
        for (uint32_t i = 0; i < types.size(); ++i)
            bindings[i] = {i, types[i], 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = uint32_t(bindings.size());
        info.pBindings = bindings.data();
        VkDescriptorSetLayout ds{};
        Check(vkCreateDescriptorSetLayout(device, &info, nullptr, &ds), "descriptor layout");
        setLayout = lut::DescriptorSetLayout(device, ds);
        const VkDescriptorSetLayout sets[]{sceneLayout, ds};
        VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 128};
        VkPipelineLayoutCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        ci.setLayoutCount = 2;
        ci.pSetLayouts = sets;
        ci.pushConstantRangeCount = 1;
        ci.pPushConstantRanges = &push;
        VkPipelineLayout raw{};
        Check(vkCreatePipelineLayout(device, &ci, nullptr, &raw), "pipeline layout");
        layout = lut::PipelineLayout(device, raw);
        pipeline = CreateFullscreenEffectPipeline(window, raw, "Assets/Shaders/spirv/rtgi_trace.frag.spv",
            VK_FORMAT_R16G16B16A16_SFLOAT);

        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = si.minFilter = VK_FILTER_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkSampler s{};
        Check(vkCreateSampler(device, &si, nullptr, &s), "sampler");
        sampler = lut::Sampler(device, s);
        const VkDescriptorPoolSize sizes[]{{kImage, 3 * count}, {kStorage, 3 * count}, {kWorld, count}};
        VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pi.maxSets = count;
        pi.poolSizeCount = 3;
        pi.pPoolSizes = sizes;
        VkDescriptorPool p{};
        Check(vkCreateDescriptorPool(device, &pi, nullptr, &p), "descriptor pool");
        pool = lut::DescriptorPool(device, p);
        VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool = p;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &ds;
        for (auto& slot : slots) Check(vkAllocateDescriptorSets(device, &alloc, &slot.set), "descriptor set");
    }

    void Bind(VkDevice device, Slot& slot, Inputs inputs, const RayQueryScene::Inputs& rays) {
        VkWriteDescriptorSetAccelerationStructureKHR as{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
        as.accelerationStructureCount = 1;
        as.pAccelerationStructures = &rays.world;
        const VkDescriptorImageInfo images[]{
            {sampler.handle, inputs.depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
            {sampler.handle, inputs.normal, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {sampler.handle, inputs.mask, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        const VkDescriptorBufferInfo buffers[]{
            {rays.meshes, 0, VK_WHOLE_SIZE}, {materials->entries.buffer, 0, VK_WHOLE_SIZE},
            {materials->texels.buffer, 0, VK_WHOLE_SIZE}};
        std::array<VkWriteDescriptorSet, types.size()> writes{};
        for (uint32_t i = 0; i < writes.size(); ++i) {
            auto& w = writes[i];
            w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = slot.set;
            w.dstBinding = i;
            w.descriptorCount = 1;
            w.descriptorType = types[i];
            if (i < 3) w.pImageInfo = &images[i];
            else if (i < 6) w.pBufferInfo = &buffers[i - 3];
            else w.pNext = &as;
        }
        vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
        slot.retained = materials;
    }
};

RtgiTrace::RtgiTrace() = default;
RtgiTrace::~RtgiTrace() = default;
void RtgiTrace::Invalidate() {
    mFailure.clear();
    if (mImpl) mImpl->materials.reset();
}
void RtgiTrace::Shutdown() {
    mFailure.clear();
    mImpl.reset();
}
RtgiTrace::Dispatch RtgiTrace::Current() const { return mImpl->dispatch; }
bool RtgiTrace::ResetHistory() const { return mImpl->reset; }

bool RtgiTrace::Prepare(const lut::VulkanWindow& window, const lut::Allocator& allocator, size_t slot, size_t frameCount,
    bool requested, const RayQueryScene* scene, const RtgiSettings& settings, Inputs inputs, VkExtent2D extent,
    std::span<const RayQueryGeometry> geometry, const EngineModel& model, std::span<const DdgiTexture> textures,
    RtgiStatus& status) {
    status = {};
    // Only this frame slot is retired. Other slots may still trace against a
    // previous material table, even if the user just changed the GI method.
    if (mImpl && slot < mImpl->slots.size()) mImpl->slots[slot].retained.reset();
    if (!requested || !scene || !extent.width || !extent.height) {
        Invalidate();
        if (requested) status.message = "RTGI ray scene unavailable";
        return false;
    }
    try {
        const auto rays = scene->LightingInputs();
        // Do not recompile a broken pipeline or upload the same oversized
        // material table every fallback frame. Toggling RTGI also retries.
        if (!mFailure.empty() && !rays.layoutChanged && !rays.materialsChanged) {
            status.message = mFailure;
            return false;
        }
        mFailure.clear();
        if (rays.batches.empty()) throw lut::Error("RTGI has no rigid geometry");
        if (!mImpl || frameCount != mImpl->slots.size())
            mImpl = std::make_unique<Impl>(window, inputs.sceneLayout, uint32_t(frameCount));
        auto& rt = *mImpl;
        auto& frame = rt.slots.at(slot);
        const bool rebuild = !rt.materials || rays.layoutChanged || rays.materialsChanged;
        rt.reset = rebuild || rt.dispatch.settings != settings || rays.rigidCutoutsChanged ||
            bool(rays.cutouts) != bool(rt.dispatch.cutouts);
        if (rebuild) {
            const auto data = BuildDdgiMaterials(rays.batches, geometry, model, textures);
            auto table = std::make_shared<Materials>();
            table->entries = Upload(allocator, data.materials, rt.limit);
            table->texels = Upload(allocator, data.texels, rt.limit);
            rt.materials = std::move(table);
        }
        rt.Bind(window.device, frame, inputs, rays);
        rt.dispatch = {rt.pipeline.handle, rt.layout.handle, frame.set, rays.cutouts, settings};
        status.width = settings.halfResolution ? (extent.width + 1) / 2 : extent.width;
        status.height = settings.halfResolution ? (extent.height + 1) / 2 : extent.height;
        status.rayBudget = uint64_t(status.width) * status.height *
            std::clamp(settings.samples, 1, RtgiSettings::kMaxSamples);
        status.active = true;
        return true;
    } catch (const std::exception& ex) {
        Invalidate();
        mFailure = status.message = ex.what();
        return false;
    }
}
} // namespace engine
