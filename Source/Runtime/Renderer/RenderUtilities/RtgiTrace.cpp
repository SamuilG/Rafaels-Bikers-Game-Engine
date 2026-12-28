#include "RtgiTrace.hpp"
#include "ScreenSpaceGi.hpp"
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
lut::Buffer Upload(const lut::Allocator& allocator, const std::vector<T>& items, VkDeviceSize limit, bool lightIndex = false) {
    const auto size = items.size() * sizeof(T);
    if (!size || size > limit) throw lut::Error("RTGI material table outside device limits");
    VmaAllocationCreateFlags flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
    // A large index persists across pickup and skin changes. Keep it out
    // of the small host-visible blocks used by per-frame geometry uploads.
    if (lightIndex && size >= (4u << 20)) flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    auto data = lut::create_buffer(allocator, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, flags);
    Check(vmaCopyMemoryToAllocation(allocator.allocator, items.data(), data.allocation, 0, size), "upload");
    return data;
}
struct Materials {
    lut::Buffer entries;
    std::shared_ptr<const lut::Buffer> texels;
    std::shared_ptr<const DdgiMaterialCache> cache;
    uint32_t emitterCount{};
    bool emitterFallback{};
};
struct Slot {
    VkDescriptorSet set{};
    std::shared_ptr<const Materials> retained;
};
}

struct RtgiTrace::Impl {
    lut::DescriptorSetLayout setLayout, historyLayout;
    lut::PipelineLayout layout;
    lut::Pipeline pipeline, guided;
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
        historyLayout = ScreenSpaceGi::CreateFilterLayout(device);
        const VkDescriptorSetLayout sets[]{sceneLayout, ds, historyLayout.handle};
        VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 128};
        VkPipelineLayoutCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        ci.setLayoutCount = 3;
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
            {materials->texels->buffer, 0, VK_WHOLE_SIZE}};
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
        const auto rigid = scene->LightingInputs();
        const auto poses = settings.UsesSkins() ? scene->SurfaceInputs() : rigid;
        // Shadow and occlusion-only hits never index a skinned material.
        const bool surfaces = settings.UsesSkins() && settings.skinnedBounce;
        const auto& rays = surfaces ? poses : rigid;
        const bool emitters = settings.Guided() && settings.sampleEmitters;
        // Do not recompile a broken pipeline or upload the same oversized
        // material table every fallback frame. Toggling RTGI also retries.
        if (!mFailure.empty() && !rays.layoutChanged && !rays.materialsChanged &&
            mFailedSettings == settings) {
            status.message = mFailure;
            return false;
        }
        mFailure.clear();
        if (rays.batches.empty()) throw lut::Error("RTGI has no rigid geometry");
        if (!mImpl || frameCount != mImpl->slots.size())
            mImpl = std::make_unique<Impl>(window, inputs.sceneLayout, uint32_t(frameCount));
        auto& rt = *mImpl;
        auto& frame = rt.slots.at(slot);
        if (settings.Guided() && !rt.guided.handle)
            rt.guided = CreateFullscreenEffectPipeline(window, rt.layout.handle, "Assets/Shaders/spirv/rtgi_guided.frag.spv",
                VK_FORMAT_R16G16B16A16_SFLOAT);
        const auto& last = rt.dispatch.settings;
        const bool rebuild = !rt.materials || rays.layoutChanged || rays.materialsChanged ||
            (last.UsesSkins() && last.skinnedBounce) != surfaces ||
            (last.Guided() && last.sampleEmitters) != emitters ||
            (emitters && (rays.rigidCutoutsChanged || MovedDdgiEmitter(rigid.moved, model)));
        rt.reset = rebuild || last != settings || poses.skinnedCount != rt.dispatch.skinnedCount ||
            poses.layoutChanged || rays.rigidCutoutsChanged ||
            bool(rays.cutouts) != bool(rt.dispatch.cutouts);
        if (rebuild) {
            auto buildTable = [&](bool indexLights) {
                auto table = std::make_shared<Materials>();
                auto data = BuildDdgiMaterials(rays.batches, geometry, model, textures, indexLights,
                    rt.materials ? rt.materials->cache.get() : nullptr, rays.cutouts != 0, true);
                table->entries = Upload(allocator, data.materials, rt.limit);
                table->texels = data.reuseTexels ? rt.materials->texels :
                    std::make_shared<lut::Buffer>(Upload(allocator, data.texels, rt.limit, data.emitterCount != 0));
                table->emitterCount = data.emitterCount;
                table->cache = std::move(data.cache);
                table->emitterFallback = emitters && !indexLights;
                return table;
            };
            try {
                rt.materials = buildTable(emitters);
            } catch (const lut::Error&) {
                // A large optional grid may exceed maxStorageBufferRange or
                // fail to fit. Repack texture offsets and keep all hit emission.
                if (!emitters) throw;
                rt.materials = buildTable(false);
            }
        }
        rt.Bind(window.device, frame, inputs, rays);
        rt.dispatch = {settings.Guided() ? rt.guided.handle : rt.pipeline.handle, rt.layout.handle, frame.set,
            rays.cutouts, settings, uint32_t(rigid.batches.size()), poses.skinnedCount, rt.materials->emitterCount,
            poses.changedPoses};
        status.width = settings.halfResolution ? (extent.width + 1) / 2 : extent.width;
        status.height = settings.halfResolution ? (extent.height + 1) / 2 : extent.height;
        const uint64_t cells = uint64_t(status.width) * status.height;
        status.rayBudget = cells * std::clamp(settings.samples, 1, RtgiSettings::kMaxSamples);
        status.skinnedCount = poses.skinnedCount;
        status.emitterCount = rt.materials->emitterCount;
        status.emitterFallback = rt.materials->emitterFallback;
        if (status.emitterCount && settings.debug != RtgiDebug::Sun && settings.debug != RtgiDebug::LocalLights) {
            const uint64_t rate = std::clamp(settings.emitterRate, 1, 4);
            status.emitterRayBudget = (cells / 4) * rate + std::min(cells % 4, rate);
        }
        status.active = true;
        return true;
    } catch (const std::exception& ex) {
        Invalidate();
        mFailedSettings = settings;
        mFailure = status.message = ex.what();
        return false;
    }
}
} // namespace engine
