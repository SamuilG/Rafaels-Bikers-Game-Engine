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
constexpr auto kUniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr VkDescriptorSetLayoutBinding probeBindings[]{
    {3, kStorage, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
    {6, kUniform, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
    {17, kStorage, 1, VK_SHADER_STAGE_FRAGMENT_BIT}};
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
struct ReservoirPlanes {
    static constexpr VkDeviceSize bytesPerCell = 2 * 32; // Two std430 GiReservoir records.
    static constexpr VkDeviceSize bounceBytesPerCell = 2 * 16; // Two independent uvec4 histories.
    lut::Buffer storage;
    VkDeviceAddress address{};
    VkDeviceSize bytes{};
    VkDeviceSize bounceBytes{};
    std::vector<GpuLight> lights;

    ReservoirPlanes(const lut::VulkanWindow& window, const lut::Allocator& allocator, VkDeviceSize cells, bool hybrid) {
        VkPhysicalDeviceFeatures features{};
        vkGetPhysicalDeviceFeatures(window.physicalDevice, &features);
        if (!features.fragmentStoresAndAtomics)
            throw lut::Error("ReSTIR GI requires fragment shader storage writes");
        // Two frame planes of two 16-byte vectors per cell (rtgi_reservoir.glsl).
        // Device addresses avoid spending extra descriptor slots in the cache variant.
        bytes = cells * bytesPerCell;
        bounceBytes = hybrid ? cells * bounceBytesPerCell : 0;
        // One aligned trailing word is counted on the GPU and retired asynchronously.
        const auto transfer = hybrid ? VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT : 0u;
        storage = lut::create_buffer(allocator, bytes + bounceBytes + (hybrid ? 16 : 0), transfer | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
        VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        info.buffer = storage.buffer;
        address = vkGetBufferDeviceAddress(window.device, &info);
        if (!address) throw lut::Error("ReSTIR GI reservoir address unavailable");
        address += storage.offset;
    }

    bool UpdateLights(std::span<const GpuLight> current) {
        // Drop stale bounce radiance on discontinuities. Small continuous
        // motions instead rely on the short, bounded reservoir lifetime.
        bool changed = current.size() != lights.size();
        for (size_t i = 0; !changed && i < current.size(); ++i) {
            const auto& a = current[i];
            const auto& b = lights[i];
            const float range = std::max(.5f, .15f * a.direction.w);
            const glm::vec3 previous = glm::vec3(b.color) * b.color.w;
            changed = a.position.w != b.position.w || (a.color.w > 0.f) != (b.color.w > 0.f) ||
                glm::distance(a.position, b.position) > (a.position.w == 0.f ? .1f : range) ||
                glm::distance(a.direction, b.direction) > .25f || a.params.w != b.params.w ||
                (a.position.w == 2.f && glm::distance(glm::vec2(a.params), glm::vec2(b.params)) > .02f) ||
                glm::distance(glm::vec3(a.color) * a.color.w, previous) > .15f * std::max(.01f, glm::length(previous));
        }
        // Compare consecutive submissions, not the accumulated travel of a headlight.
        lights.assign(current.begin(), current.end());
        return changed;
    }
};
struct Slot {
    VkDescriptorSet set{}, cacheSet{};
    std::shared_ptr<const Materials> retained;
    std::shared_ptr<const ReservoirPlanes> reservoirs;
    lut::Buffer counter;
    uint64_t budget{};
};
}

struct RtgiTrace::Impl {
    lut::DescriptorSetLayout setLayout, historyLayout, probeLayout;
    lut::PipelineLayout layout, cacheLayout;
    lut::Pipeline pipeline, guided, restir, cached, cachedGuided, cachedRestir, hybrid, cachedHybrid;
    std::string cacheFailure;
    lut::Sampler sampler;
    lut::DescriptorPool pool;
    std::vector<Slot> slots;
    std::shared_ptr<const Materials> materials;
    std::shared_ptr<ReservoirPlanes> reservoirs;
    VkDeviceSize limit{};
    VkExtent2D failedExtent{};
    bool reset{}, supportsCache{}, sharedEmitters{};
    Dispatch dispatch{};

    Impl(const lut::VulkanWindow& window, VkDescriptorSetLayout sceneLayout, uint32_t count) : slots(count) {
        const auto device = window.device;
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(window.physicalDevice, &props);
        limit = props.limits.maxStorageBufferRange;
        // Three material/mesh buffers plus two atlas buffers in the trace,
        // six storage buffers in the DDGI compute layout. Check before
        // creating either optional layout, even on four-SSBO devices.
        supportsCache = props.limits.maxPerStageDescriptorStorageBuffers >= 6 &&
            props.limits.maxDescriptorSetStorageBuffers >= 6;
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
        const VkDescriptorPoolSize sizes[]{{kImage, 3 * count}, {kStorage, 5 * count}, {kWorld, count}, {kUniform, count}};
        VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pi.maxSets = 2 * count;
        pi.poolSizeCount = uint32_t(std::size(sizes));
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
            {rays.meshes, 0, VK_WHOLE_SIZE}, {inputs.emitters ? inputs.emitters.materials : materials->entries.buffer, 0, VK_WHOLE_SIZE},
            {inputs.emitters ? inputs.emitters.texels : materials->texels->buffer, 0, VK_WHOLE_SIZE}};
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
    if (mImpl) {
        mImpl->materials.reset();
        mImpl->reservoirs.reset();
        mImpl->cacheFailure.clear();
    }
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
    if (mImpl && slot < mImpl->slots.size()) {
        mImpl->slots[slot].retained.reset();
        auto& old = mImpl->slots[slot];
        const uint64_t w = settings.halfResolution ? (extent.width+1)/2 : extent.width;
        const uint64_t h = settings.halfResolution ? (extent.height+1)/2 : extent.height;
        if (requested && settings.Hybrid() && old.counter.buffer && old.reservoirs &&
            old.reservoirs == mImpl->reservoirs && old.reservoirs->bounceBytes == w*h*ReservoirPlanes::bounceBytesPerCell &&
            old.budget == w*h*std::clamp(settings.secondBounceBudget,0,100)/100) {
            status.secondBounceCountValid = vmaCopyAllocationToMemory(allocator.allocator,old.counter.allocation,0,
                &status.secondBounceRays,sizeof(uint32_t)) == VK_SUCCESS;
        }
        old.reservoirs.reset();
        if (!requested || !settings.Hybrid()) old.counter = {};
    }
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
        const bool emitters = !inputs.emitters && settings.Guided() && settings.sampleEmitters;
        // Do not recompile a broken pipeline or upload the same oversized
        // material table every fallback frame. Toggling RTGI also retries.
        const bool resized = mImpl && (mImpl->failedExtent.width != extent.width ||
            mImpl->failedExtent.height != extent.height);
        if (!mFailure.empty() && !rays.layoutChanged && !rays.materialsChanged &&
            mFailedSettings == settings && !(settings.Restir() && resized)) {
            status.message = mFailure;
            return false;
        }
        mFailure.clear();
        if (rays.batches.empty()) throw lut::Error("RTGI has no rigid geometry");
        if (!mImpl || frameCount != mImpl->slots.size())
            mImpl = std::make_unique<Impl>(window, inputs.sceneLayout, uint32_t(frameCount));
        auto& rt = *mImpl;
        auto& frame = rt.slots.at(slot);
        const auto width = settings.halfResolution ? (extent.width + 1) / 2 : extent.width;
        const auto height = settings.halfResolution ? (extent.height + 1) / 2 : extent.height;
        const uint64_t cells = uint64_t(width) * height;
        const bool newPlanes = settings.Restir() && (!rt.reservoirs || rt.reservoirs->bytes != cells * ReservoirPlanes::bytesPerCell ||
            bool(rt.reservoirs->bounceBytes) != settings.Hybrid());
        if (!settings.Restir()) rt.reservoirs.reset();
        else {
            if (newPlanes) rt.reservoirs = std::make_shared<ReservoirPlanes>(window, allocator, cells, settings.Hybrid());
            auto& pipeline = settings.Hybrid() ? rt.hybrid : rt.restir;
            if (!pipeline.handle)
                pipeline = CreateFullscreenEffectPipeline(window, rt.layout.handle, settings.Hybrid() ?
                    "Assets/Shaders/spirv/rtgi_guided_restir_hybrid.frag.spv" :
                    "Assets/Shaders/spirv/rtgi_guided_restir.frag.spv", VK_FORMAT_R16G16B16A16_SFLOAT);
            if (settings.Hybrid() && !frame.counter.buffer)
                frame.counter = lut::create_buffer(allocator, sizeof(uint32_t), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                    VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT, VMA_MEMORY_USAGE_AUTO_PREFER_HOST);
        }
        if (settings.Guided() && !settings.Restir() && !rt.guided.handle)
            rt.guided = CreateFullscreenEffectPipeline(window, rt.layout.handle, "Assets/Shaders/spirv/rtgi_guided.frag.spv",
                VK_FORMAT_R16G16B16A16_SFLOAT);
        auto last = rt.dispatch.settings;
        last.cachePreviewEv = settings.cachePreviewEv; // Display-only changes preserve accumulated light.
        last.bounceView = settings.bounceView;
        last.geometryUpsampling = settings.geometryUpsampling;
        last.planeTolerance = settings.planeTolerance;
        last.upsampleNormalThreshold = settings.upsampleNormalThreshold;
        if (last.ddgiCache != settings.ddgiCache || last.technique != settings.technique || last.Hybrid() != settings.Hybrid())
            rt.cacheFailure.clear();
        // The direct pass owns all eligible sources, including the extra
        // guided proposal. Other emission still comes from ordinary hits.
        const bool rebuild = inputs.emitters ? !rt.sharedEmitters || inputs.emitters.changed :
            !rt.materials || rays.layoutChanged || rays.materialsChanged ||
            (last.UsesSkins() && last.skinnedBounce) != surfaces ||
            (last.Guided() && last.sampleEmitters) != emitters ||
            (emitters && (rays.rigidCutoutsChanged || MovedDdgiEmitter(rigid.moved, model)));
        rt.reset = newPlanes || rebuild || last != settings || poses.skinnedCount != rt.dispatch.skinnedCount ||
            inputs.localShadowMask != rt.dispatch.localShadowMask ||
            poses.layoutChanged || rays.rigidCutoutsChanged ||
            bool(rays.cutouts) != bool(rt.dispatch.cutouts);
        rt.sharedEmitters = bool(inputs.emitters);
        if (inputs.emitters) rt.materials.reset();
        else if (rebuild) {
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
        const uint32_t guidedCount = rt.materials ? rt.materials->emitterCount : 0u;
        rt.dispatch = {settings.Hybrid() ? rt.hybrid.handle : settings.Restir() ? rt.restir.handle : settings.Guided() ? rt.guided.handle : rt.pipeline.handle,
            rt.layout.handle, frame.set,
            rays.cutouts, settings, uint32_t(rigid.batches.size()), poses.skinnedCount, guidedCount,
            poses.changedPoses};
        rt.dispatch.localShadowMask = inputs.localShadowMask;
        status.width = width;
        status.height = height;
        if (rt.reservoirs) {
            frame.reservoirs = rt.reservoirs;
            rt.dispatch.reservoirs = rt.reservoirs->address;
            rt.dispatch.reservoirBuffer = rt.reservoirs->storage.buffer;
            rt.dispatch.reservoirBytes = status.reservoirBytes = rt.reservoirs->bytes;
            rt.dispatch.relight = rt.reservoirs->UpdateLights(inputs.lights);
            if (settings.Hybrid()) {
                status.secondBounceBytes = rt.reservoirs->bounceBytes;
                frame.budget = status.secondBounceRayBudget = cells * std::clamp(settings.secondBounceBudget,0,100)/100;
                rt.dispatch.counterOffset = rt.reservoirs->bytes + rt.reservoirs->bounceBytes;
                rt.dispatch.counterReadback = frame.counter.buffer;
            }
        }
        status.rayBudget = cells * std::clamp(settings.samples, 1, RtgiSettings::kMaxSamples);
        status.skinnedCount = poses.skinnedCount;
        status.emitterCount = guidedCount;
        status.emitterFallback = rt.materials && rt.materials->emitterFallback;
        if (status.emitterCount && settings.debug != RtgiDebug::Sun && settings.debug != RtgiDebug::LocalLights) {
            const uint64_t rate = std::clamp(settings.emitterRate, 1, 4);
            status.emitterRayBudget = (cells / 4) * rate + std::min(cells % 4, rate);
        }
        status.active = true;
        return true;
    } catch (const std::exception& ex) {
        Invalidate();
        if (mImpl) mImpl->failedExtent = extent;
        mFailedSettings = settings;
        mFailure = status.message = ex.what();
        return false;
    }
}

bool RtgiTrace::PrepareCache(const lut::VulkanWindow& window, VkDescriptorSetLayout sceneLayout, size_t slot,
    DdgiRenderer::Inputs& inputs, DdgiStatus& status) {
    auto& rt = *mImpl;
    if (!rt.cacheFailure.empty()) {
        status.message = rt.cacheFailure;
        return false;
    }
    try {
        if (!rt.supportsCache) throw lut::Error("RTGI cache requires six storage buffers");
        if (!rt.cacheLayout.handle) {
            VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            info.bindingCount = uint32_t(std::size(probeBindings));
            info.pBindings = probeBindings;
            VkDescriptorSetLayout ds{};
            Check(vkCreateDescriptorSetLayout(window.device, &info, nullptr, &ds), "cache descriptors");
            rt.probeLayout = lut::DescriptorSetLayout(window.device, ds);
            const VkDescriptorSetLayout sets[]{sceneLayout, rt.setLayout.handle, rt.historyLayout.handle, ds};
            const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 128};
            VkPipelineLayoutCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            ci.setLayoutCount = uint32_t(std::size(sets));
            ci.pSetLayouts = sets;
            ci.pushConstantRangeCount = 1;
            ci.pPushConstantRanges = &push;
            VkPipelineLayout layout{};
            Check(vkCreatePipelineLayout(window.device, &ci, nullptr, &layout), "cache layout");
            rt.cacheLayout = lut::PipelineLayout(window.device, layout);
        }
        const bool guided = rt.dispatch.settings.Guided();
        const bool restir = rt.dispatch.settings.Restir();
        const bool hybrid = rt.dispatch.settings.Hybrid();
        auto& pipeline = hybrid ? rt.cachedHybrid : restir ? rt.cachedRestir : guided ? rt.cachedGuided : rt.cached;
        if (!pipeline.handle)
            pipeline = CreateFullscreenEffectPipeline(window, rt.cacheLayout.handle,
                hybrid ? "Assets/Shaders/spirv/rtgi_guided_restir_hybrid_cache.frag.spv" :
                restir ? "Assets/Shaders/spirv/rtgi_guided_restir_cache.frag.spv" :
                guided ? "Assets/Shaders/spirv/rtgi_guided_cache.frag.spv" : "Assets/Shaders/spirv/rtgi_trace_cache.frag.spv",
                VK_FORMAT_R16G16B16A16_SFLOAT);
        auto& frame = rt.slots.at(slot);
        if (!frame.cacheSet)
            frame.cacheSet = lut::alloc_desc_set(window, rt.pool.handle, rt.probeLayout.handle);
        inputs.hitMaterials = inputs.emitters ? inputs.emitters.materials : frame.retained->entries.buffer;
        inputs.hitTexels = inputs.emitters ? inputs.emitters.texels : frame.retained->texels->buffer;
        return true;
    } catch (const std::exception& ex) {
        rt.cacheFailure = status.message = ex.what();
        return false;
    }
}

void RtgiTrace::BindCache(VkDevice device, size_t slot, const DdgiRenderer& ddgi) {
    auto& rt = *mImpl;
    auto& dispatch = rt.dispatch;
    const auto buffers = ddgi.ReflectionProbes();
    dispatch.cacheSet = rt.slots.at(slot).cacheSet;
    // While the cache fades in, old samples contain only the first
    // bounce. Shorten their tail, then restore the normal noise filter.
    // Advance with real sweeps, independently of TAA and camera resets.
    const float progress = ddgi.FixedSweepProgress();
    const float ramp = glm::smoothstep(1.f, 1.2f, progress) * (1.f - glm::smoothstep(2.f, 3.f, progress));
    dispatch.cacheHistoryLimit = 1.f - .18f * ramp * glm::smoothstep(0.f, .4f, dispatch.settings.cacheStrength);
    // After a light switches, do not integrate the previous illumination
    // over another long image-space history on top of the probe history.
    // Release the cap gradually as the new energy reaches the higher
    // bounces. Continuous lamp motion only affects the local probe queue.
    if (const auto remaining = ddgi.CacheRelightSweeps())
        dispatch.cacheHistoryLimit = std::min(dispatch.cacheHistoryLimit, .84f - .08f * float(remaining));
    std::array<VkWriteDescriptorSet, std::size(probeBindings)> writes{};
    for (size_t i = 0; i < writes.size(); ++i)
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, dispatch.cacheSet, probeBindings[i].binding,
            0, 1, probeBindings[i].descriptorType, nullptr, &buffers[i], nullptr};
    vkUpdateDescriptorSets(device, uint32_t(writes.size()), writes.data(), 0, nullptr);
    dispatch.layout = rt.cacheLayout.handle;
    dispatch.pipeline = dispatch.settings.Hybrid() ? rt.cachedHybrid.handle : dispatch.settings.Restir() ? rt.cachedRestir.handle :
        dispatch.settings.Guided() ? rt.cachedGuided.handle : rt.cached.handle;
}
} // namespace engine
