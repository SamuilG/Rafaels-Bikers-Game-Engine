#include "DdgiRenderer.hpp"
#include "FullscreenEffectPipeline.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/vkbuffer.hpp"
#include "../../Scene/RenderBatch.hpp"
#include "../../Scene/model_loader/engine_model.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace engine {
namespace {
constexpr auto kCompute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
constexpr auto kFragment = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
constexpr auto kVertex = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
constexpr auto kCopy = VK_PIPELINE_STAGE_2_COPY_BIT;
constexpr auto kClear = VK_PIPELINE_STAGE_2_CLEAR_BIT;
constexpr VkShaderStageFlags kGraphics = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr auto kRead = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
constexpr auto kWrite = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
constexpr auto kStorage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
constexpr auto kTexture = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
constexpr auto kAs = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
constexpr auto kUniform = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;

void Check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) throw lut::Error("DDGI {} failed ({})", what, int(result));
}

void Barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 src, VkAccessFlags2 before,
             VkPipelineStageFlags2 dst, VkAccessFlags2 after) {
    VkMemoryBarrier2 memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    memory.srcStageMask = src;
    memory.srcAccessMask = before;
    memory.dstStageMask = dst;
    memory.dstAccessMask = after;
    VkDependencyInfo deps{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    deps.memoryBarrierCount = 1;
    deps.pMemoryBarriers = &memory;
    vkCmdPipelineBarrier2(cmd, &deps);
}

struct alignas(16) Parameters {
    glm::vec4 origin, spacing;
    glm::uvec4 counts, work;
    glm::vec4 settings;
    glsl::EnvironmentParameters environment;
    glm::vec4 basis;
    glm::vec4 feedback;
    glm::uvec4 revision;
    glm::vec4 fine;
    glm::ivec4 ring, shift;
    glm::vec4 blendCenter;
    GpuLight lights[16];
    glm::uvec4 nearWork[DdgiSettings::kMaxBudget / 4];
    glm::vec4 sky, eye;
};
struct Composite {
    glm::mat4 inverseVP;
    glm::uvec4 flags;
};
static_assert(offsetof(Parameters, lights) == 224 && offsetof(Parameters, nearWork) == 1248 &&
    offsetof(Parameters, sky) == 5344 && sizeof(Parameters) == 5376 && sizeof(Composite) == 80);
static_assert(DdgiSettings::kMaxCount * DdgiSettings::kMaxCount * DdgiSettings::kMaxCount * 2 <= 65536);
struct Counters {
    std::uint32_t relocated, inactive, rays, placementRays;
};
static_assert(sizeof(Counters) == 16);
struct Readback {
    Counters counters;
    float drift[DdgiSettings::kMaxBudget];
};
static_assert(offsetof(Readback, drift) == sizeof(Counters));

auto Images(const DdgiRenderer::Inputs& in) {
    return std::array{in.depth, in.normal, in.mask, in.albedo, in.emission, in.scene, in.ssr, in.ao, in.material};
}

lut::Pipeline Compute(VkDevice device, VkPipelineLayout layout, const char* path) {
    const auto code = lut::load_file_u32(path);
    VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module.codeSize = code.size() * sizeof(std::uint32_t);
    module.pCode = code.data();
    VkShaderModule shader{};
    Check(vkCreateShaderModule(device, &module, nullptr, &shader), "shader");
    const lut::UniqueHandle<VkShaderModule, VkDevice, vkDestroyShaderModule> owner(device, shader);
    VkComputePipelineCreateInfo compute{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    compute.layout = layout;
    compute.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
        VK_SHADER_STAGE_COMPUTE_BIT, shader, "main"};
    VkPipeline pipeline{};
    Check(vkCreateComputePipelines(device, {}, 1, &compute, nullptr, &pipeline), "compute pipeline");
    return lut::Pipeline(device, pipeline);
}

template<typename T>
lut::Buffer Upload(const lut::Allocator& allocator, const std::vector<T>& values, VkDeviceSize maxStorage) {
    const auto size = values.size() * sizeof(T);
    if (!size || size > maxStorage) throw lut::Error("DDGI material table exceeds storage buffer limit");
    auto buffer = lut::create_buffer(allocator, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
    Check(vmaCopyMemoryToAllocation(allocator.allocator, values.data(), buffer.allocation, 0, size), "material upload");
    return buffer;
}

struct MaterialKey {
    std::uint64_t generation;
    std::uint32_t material;
    std::optional<MaterialInstance> edit;
    bool operator==(const MaterialKey&) const = default;
};

struct Materials {
    std::vector<MaterialKey> keys;
    lut::Buffer entries, texels;
    VkDeviceSize bytes{};
};

struct Grid {
    glm::vec3 origin, spacing;
    glm::uvec3 counts;
    glm::vec2 axis;
    bool operator==(const Grid&) const = default;
};

Grid Fit(const DdgiSettings& settings, std::span<const RenderBatch* const> batches, const EngineModel& model) {
    glm::vec3 center{}, size{};
    glm::uvec3 counts{};
    glm::vec2 axis(1, 0);
    for (int axis = 0; axis < 3; ++axis) {
        counts[axis] = std::clamp(settings.counts[axis], DdgiSettings::kMinCount, DdgiSettings::kMaxCount);
        center[axis] = settings.center[axis];
        size[axis] = std::clamp(settings.size[axis], DdgiSettings::kMinSize, DdgiSettings::kMaxSize);
    }
    if (settings.autoBounds) {
        glm::vec3 lo(1e30f), hi(-1e30f);
        glm::vec2 candidate = axis;
        float largest = 0;
        for (const auto* batch : batches) {
            const auto& box = batch->bounds;
            if (!box.Valid()) continue;
            lo = glm::min(lo, box.center - box.halfExtent);
            hi = glm::max(hi, box.center + box.halfExtent);
            const float area = box.halfExtent.x * box.halfExtent.z;
            const glm::vec2 x(batch->transform[0].x, batch->transform[0].z);
            if (area > largest && glm::dot(x, x) > 1e-8f) {
                candidate = glm::normalize(x);
                largest = area;
            }
        }
        if (glm::any(glm::lessThan(hi, lo))) throw lut::Error("DDGI requires valid mesh bounds");
        // A rotated building can waste half an axis-aligned grid outside its walls.
        // Try the footprint of the largest mesh and keep it only if it fits better.
        if (std::abs(candidate.y) > 0.001f) {
            glm::mat4 toGrid(1);
            toGrid[0] = {candidate.x, 0, -candidate.y, 0};
            toGrid[2] = {candidate.y, 0, candidate.x, 0};
            glm::vec3 a(1e30f), b(-1e30f);
            bool valid = true;
            for (const auto* batch : batches) {
                const auto& mesh = model.meshes.at(batch->meshIndex);
                const auto box = MakeRenderBounds(mesh.localAabbMin, mesh.localAabbMax, toGrid * batch->transform);
                if (!box.Valid()) { valid = false; break; }
                a = glm::min(a, box.center - box.halfExtent);
                b = glm::max(b, box.center + box.halfExtent);
            }
            if (valid && (b.x - a.x)*(b.z - a.z) < 0.9f*(hi.x - lo.x)*(hi.z - lo.z)) {
                lo = a;
                hi = b;
                axis = candidate;
            }
        }
        center = (lo + hi) * 0.5f;
        size = glm::max(hi - lo, glm::vec3(0.1f));
    }
    // Leave extra room for the thickness of the outermost walls in automatic mode.
    const float margin = settings.autoBounds ? 0.8f : 0.5f;
    const glm::vec3 spacing = size / (glm::vec3(counts) - 1.f + 2.f * margin);
    return {center - size * 0.5f + spacing * margin, spacing, counts, axis};
}

// Physical slots remain stable for the overlapping part of a moving volume.
// Keep a permutation on the CPU so the new slabs can be serviced first without
// duplicating ray slots or making a second GPU dispatch for lighting.
struct NearGrid {
    float scale{};
    glm::ivec3 offset{};
    std::vector<std::uint32_t> order;
    std::vector<std::uint8_t> samples;
    std::uint32_t cursor{}, valid{};

    void Locate(Parameters& params, const Grid& grid, glm::vec3 eye, float newScale,
                  std::uint32_t stride, bool reset, DdgiStatus& status) {
        const auto n = params.revision.w;
        const glm::ivec3 dims(grid.counts);
        const auto spacing = grid.spacing * newScale;
        const auto halfSpan = (glm::vec3(grid.counts) - 1.f) * 0.5f;
        const auto center = grid.origin + grid.spacing * halfSpan;
        const glm::vec3 camera(glm::dot(glm::vec2(eye.x, eye.z), grid.axis), eye.y,
            eye.z * grid.axis.x - eye.x * grid.axis.y);
        const auto limit = glm::floor((halfSpan + params.basis.z) * (1.f / newScale - 1.f));
        const auto continuous = glm::clamp((camera - center) / spacing, -limit, limit);
        glm::ivec3 next(glm::round(continuous));
        const bool rescale = scale != newScale;
        if (!reset && !rescale) {
            // Avoid repeatedly swapping a slab when hovering near a snap plane.
            for (int a = 0; a < 3; ++a)
                if (std::abs(continuous[a] - offset[a]) < 0.6f) next[a] = offset[a];
        }
        const auto movement = rescale ? dims : next - offset;
        offset = next;
        scale = newScale;
        const auto ring = ((offset % dims) + dims) % dims;
        params.fine = glm::vec4(center + (glm::vec3(offset) - halfSpan) * spacing, scale);
        params.ring = glm::ivec4(ring, 0);
        params.shift = glm::ivec4(movement, 0);
        params.blendCenter = glm::vec4(continuous - glm::vec3(offset), 0);

        if (reset) {
            order.resize(n);
            for (std::uint32_t i = 0; i < n; ++i) order[i] = (i * stride) % n;
            samples.assign(n, 0);
            cursor = valid = 0;
        } else if (movement != glm::ivec3(0)) {
            // Match ddgi_scroll.comp, including diagonal steps and teleports.
            for (std::uint32_t slot = 0; slot < n; ++slot) {
                const auto row = slot / grid.counts.x;
                const glm::ivec3 physical(slot % grid.counts.x, row % grid.counts.y, row / grid.counts.y);
                const auto previous = (physical + dims - ring) % dims + movement;
                if (glm::all(glm::greaterThanEqual(previous, glm::ivec3(0))) && glm::all(glm::lessThan(previous, dims)))
                    continue;
                ++status.scrolled;
                if (samples[slot]) --valid;
                samples[slot] = 0;
            }
            std::rotate(order.begin(), order.begin() + cursor, order.end());
            std::stable_partition(order.begin(), order.end(), [&](auto slot) { return samples[slot] == 0; });
            cursor = 0;
        }
    }

    void Schedule(Parameters& params, DdgiStatus& status) {
        const auto n = params.revision.w;
        for (std::uint32_t i = 0; i < status.nearUpdated; ++i) {
            const auto id = order[cursor];
            if (++cursor == n) cursor = 0;
            if (samples[id] == 0) ++valid;
            params.nearWork[i / 4][i % 4] = (n + id) | (std::uint32_t(samples[id] & 127u) << 16);
            samples[id] = (samples[id] & 127u) + 1u;
        }
        status.nearValid = valid;
    }
};

// Ignore camera matrices, raster shadow assignments and specular-only edits.
// Only the light inputs actually used by the diffuse trace can trigger a response.
struct LightingState {
    std::uint32_t count{};
    GpuLight lights[16]{};
    glsl::EnvironmentParameters environment{};
    bool Update(const Parameters& params) {
        bool changed = count != params.work.w ||
            environment.scalesRotation != params.environment.scalesRotation ||
            environment.tintSaturation != params.environment.tintSaturation;
        environment = params.environment;
        count = params.work.w;
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto& source = params.lights[i];
            auto& old = lights[i];
            if (source.position != old.position || source.color != old.color ||
                source.direction != old.direction || glm::vec2(source.params) != glm::vec2(old.params))
                changed = true;
            old = source;
        }
        return changed;
    }
};

// Read back completed frame slots only. Evaluate full sweeps so a quiet slice
// or a high near-grid budget cannot mask changes in the other layer.
struct Convergence {
    DdgiSettings inputs{};
    VkImageView irradiance{};
    std::uint64_t epoch{};
    struct Layer {
        double sum{};
        std::uint32_t active{};
        float Mean() const { return active ? float(sum / active) : 0.f; }
    } layers[2];
    std::uint32_t frames{}, sweeps{}, stable{};
    float drift{};
    float retained{1.f};
    bool sleeping{};

    void Observe(const Readback& data, std::uint32_t count, std::uint32_t fixed, std::uint32_t sweepFrames) {
        for (std::uint32_t i = 0; i < count; ++i) {
            const float delta = data.drift[i];
            if (delta < 0.f) continue; // inactive probe
            auto& layer = layers[i >= fixed];
            layer.sum += std::isfinite(delta) ? delta : 1.f;
            ++layer.active;
        }
        if (++frames < sweepFrames) return;
        frames = 0;
        ++sweeps;
        drift = std::max(layers[0].Mean(), layers[1].Mean());
        layers[0] = layers[1] = {};
        stable = drift <= inputs.convergenceThreshold ? stable + 1 : 0;
        // Small per-sweep changes can hide slow indirect energy buildup.
        // Give multi-bounce lighting at least three history half-lives.
        retained *= std::clamp(inputs.hysteresis, 0.f, DdgiSettings::kMaxHysteresis);
        const bool warm = !inputs.multiBounce || inputs.feedback <= 0.f || retained <= 0.125f;
        sleeping = sweeps >= 12 && stable >= 3 && warm;
    }

    void CheckInputs(DdgiSettings next, VkImageView environment, bool dirty) {
        // Receiver-only controls do not change any cached lighting.
        next.showProbes = next.indirectOnly = false;
        next.skyOnly = next.skyOcclusion = false;
        next.skyIntensity = 1.f; // Applied only at the receiver.
        next.intensity = 1.f;
        if (!next.nearField) next.nearScale = next.nearBudget = 0.f;
        if (!dirty && inputs == next && irradiance == environment) return;
        ++epoch;
        inputs = next;
        irradiance = environment;
        frames = sweeps = stable = 0;
        retained = 1.f;
        layers[0] = layers[1] = {};
        drift = 0.f;
        sleeping = false;
    }
};

struct Volume {
    Grid grid{};
    lut::Buffer probes, rays, placements;
    VkDeviceSize probeBytes{}, rayBytes{}, placementBytes{};
    std::uint32_t count{}, stride{}, cursor{}, sweep{}, valid{};
    std::uint32_t placementRevision{};
    std::uint64_t tlasBuilds{};
    NearGrid detail;
    LightingState lighting;
    std::uint32_t lightFrames{}, geometryFrames{}, relightFrames{};
    Convergence convergence;
    Counters lastStats{};
    VkImageView skybox{};
    bool skyEnabled{};
    float skyDistance{}, skyContribution{}, skyClamp{};
};

struct Frame {
    VkDescriptorSet set{};
    lut::Buffer parameters, counters;
    std::uint64_t statsEpoch{};
    std::uint64_t driftEpoch{};
    std::uint32_t measured{};
    std::shared_ptr<Volume> volume;
    std::shared_ptr<Materials> materials;
};

struct Pipelines {
    lut::DescriptorSetLayout bindings;
    lut::PipelineLayout layout;
    lut::Pipeline scroll, placement, trace, integrate, filter, composite, markers;
    lut::Sampler sampler;
    lut::DescriptorPool pool;
    VkDeviceSize maxStorage{};
    std::vector<Frame> frames;

    Pipelines(const lut::VulkanWindow& window, const lut::Allocator& allocator, std::size_t frameCount);
    void Bind(VkDevice, const Frame&, const RayQueryScene::Inputs&, const DdgiRenderer::Inputs&) const;
};

Pipelines::Pipelines(const lut::VulkanWindow& window, const lut::Allocator& allocator, std::size_t frameCount) {
    const auto device = window.device;
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(window.physicalDevice, &props);
    maxStorage = props.limits.maxStorageBufferRange;
    if (props.limits.maxPerStageDescriptorStorageBuffers < 6)
        throw lut::Error("DDGI requires six compute storage buffers");

    constexpr auto cs = VK_SHADER_STAGE_COMPUTE_BIT;
    constexpr auto fs = VK_SHADER_STAGE_FRAGMENT_BIT;
    std::array<VkDescriptorSetLayoutBinding, 19> entries{};
    entries[0] = {0, kAs, 1, cs};
    for (std::uint32_t i = 1; i <= 5; ++i)
        entries[i] = {i, kStorage, 1, VkShaderStageFlags(i == 3 ? cs | fs : cs)};
    entries[6] = {6, kUniform, 1, cs | kGraphics};
    entries[7] = {7, kTexture, 1, cs | fs};
    for (std::uint32_t i = 8; i < 17; ++i) entries[i] = {i, kTexture, 1, fs};
    entries[17] = {17, kStorage, 1, cs | kGraphics};
    entries[18] = {18, kTexture, 1, cs};
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = static_cast<std::uint32_t>(entries.size());
    setInfo.pBindings = entries.data();
    VkDescriptorSetLayout setLayout{};
    Check(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &setLayout), "bindings");
    bindings = lut::DescriptorSetLayout(device, setLayout);

    const VkPushConstantRange range{kGraphics, 0, sizeof(Composite)};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &setLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &range;
    VkPipelineLayout rawLayout{};
    Check(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &rawLayout), "pipeline layout");
    layout = lut::PipelineLayout(device, rawLayout);
    scroll = Compute(device, rawLayout, "Assets/Shaders/spirv/ddgi_scroll.comp.spv");
    placement = Compute(device, rawLayout, "Assets/Shaders/spirv/ddgi_placement.comp.spv");
    trace = Compute(device, rawLayout, "Assets/Shaders/spirv/ddgi_trace.comp.spv");
    integrate = Compute(device, rawLayout, "Assets/Shaders/spirv/ddgi_integrate.comp.spv");
    filter = Compute(device, rawLayout, "Assets/Shaders/spirv/ddgi_filter.comp.spv");
    composite = CreateFullscreenEffectPipeline(window, rawLayout, "Assets/Shaders/spirv/ddgi_composite.frag.spv",
        VK_FORMAT_R16G16B16A16_SFLOAT);
    markers = CreateFullscreenEffectPipeline(window, rawLayout, "Assets/Shaders/spirv/ddgi_probes.frag.spv",
        VK_FORMAT_R16G16B16A16_SFLOAT, 7, 1, VK_FORMAT_UNDEFINED, nullptr, VK_FORMAT_UNDEFINED,
        "Assets/Shaders/spirv/ddgi_probes.vert.spv");

    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VkSampler nearest{};
    Check(vkCreateSampler(device, &samplerInfo, nullptr, &nearest), "nearest sampler");
    sampler = lut::Sampler(device, nearest);

    const auto n = static_cast<std::uint32_t>(frameCount);
    const VkDescriptorPoolSize sizes[]{{kAs, n}, {kStorage, 6*n}, {kUniform, n}, {kTexture, 11*n}};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = n;
    poolInfo.poolSizeCount = std::size(sizes);
    poolInfo.pPoolSizes = sizes;
    VkDescriptorPool rawPool{};
    Check(vkCreateDescriptorPool(device, &poolInfo, nullptr, &rawPool), "descriptor pool");
    pool = lut::DescriptorPool(device, rawPool);
    frames.resize(frameCount);
    for (auto& frame : frames) {
        frame.set = lut::alloc_desc_set(window, rawPool, setLayout);
        frame.parameters = lut::create_buffer(allocator, sizeof(Parameters), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT);
        frame.counters = lut::create_buffer(allocator, sizeof(Readback), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT);
    }
}

void Pipelines::Bind(VkDevice device, const Frame& frame, const RayQueryScene::Inputs& rays,
    const DdgiRenderer::Inputs& inputs) const {
    VkWriteDescriptorSetAccelerationStructureKHR top{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    top.accelerationStructureCount = 1;
    top.pAccelerationStructures = &rays.world;
    std::array<VkWriteDescriptorSet, 19> writes{};
    for (std::uint32_t i = 0; i < writes.size(); ++i) {
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = frame.set;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
    }
    writes[0].descriptorType = kAs;
    writes[0].pNext = &top;
    const VkDescriptorBufferInfo buffers[]{
        {rays.meshes, 0, VK_WHOLE_SIZE}, {frame.volume->rays.buffer, 0, VK_WHOLE_SIZE},
        {frame.volume->probes.buffer, 0, VK_WHOLE_SIZE}, {frame.materials->entries.buffer, 0, VK_WHOLE_SIZE},
        {frame.materials->texels.buffer, 0, VK_WHOLE_SIZE}, {frame.parameters.buffer, 0, sizeof(Parameters)}
    };
    for (std::size_t i = 0; i < std::size(buffers); ++i) {
        writes[i+1].descriptorType = i == 5 ? kUniform : kStorage;
        writes[i+1].pBufferInfo = &buffers[i];
    }
    const auto views = Images(inputs);
    VkDescriptorImageInfo images[10]{};
    images[0] = {inputs.environmentSampler, inputs.irradiance, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    for (std::size_t i = 0; i < views.size(); ++i)
        images[i+1] = {sampler.handle, views[i].view, i == 0
            ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    for (std::size_t i = 0; i < std::size(images); ++i) {
        writes[i+7].descriptorType = kTexture;
        writes[i+7].pImageInfo = &images[i];
    }
    const VkDescriptorBufferInfo placementBuffer{frame.volume->placements.buffer, 0, VK_WHOLE_SIZE};
    writes[17].descriptorType = kStorage;
    writes[17].pBufferInfo = &placementBuffer;
    const VkDescriptorImageInfo sky{inputs.environmentSampler, inputs.skybox, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    writes[18].descriptorType = kTexture;
    writes[18].pImageInfo = &sky;
    vkUpdateDescriptorSets(device, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
}
} // namespace

struct DdgiRenderer::Impl {
    std::unique_ptr<Pipelines> pipelines;
    std::shared_ptr<Materials> materials;
    std::shared_ptr<Volume> volume;
    std::vector<MaterialKey> keys;
    std::string failure;
    Inputs inputs{};
    VkExtent2D extent{};
    Composite composite{};
    glm::mat4 viewProjection{};
    glm::vec4 feedback{};
    std::uint64_t statsEpoch{};
    bool showProbes{};
    std::size_t slot{};
    std::uint32_t updateCount{}, resetSequence{};
    bool autoBounds{};
    bool clear{}, scroll{};
};

DdgiRenderer::DdgiRenderer() = default;
DdgiRenderer::~DdgiRenderer() = default;
void DdgiRenderer::Shutdown() { mImpl.reset(); }

void DdgiRenderer::Invalidate() {
    if (!mImpl) return;
    mImpl->materials.reset();
    mImpl->volume.reset();
    mImpl->failure.clear();
}

bool DdgiRenderer::Prepare(const lut::VulkanWindow& window, const lut::Allocator& allocator,
    std::size_t slot, std::size_t frameCount, const RayQueryScene* rayScene, const RayQueryStatistics& rayStats,
    const DdgiSettings& settings, std::uint32_t resetSequence, const glsl::SceneUniform& scene,
    VkExtent2D extent, const Inputs& inputs, std::span<const RayQueryGeometry> geometry,
    const EngineModel& model, std::span<const DdgiTexture> textures, DdgiStatus& status) {
    status = {};
    // RenderSystem has waited for this frame's fence. Older submissions retain
    // their own bindings, volume and material tables across edits and resizes.
    if (mImpl && mImpl->pipelines) {
        auto& retired = mImpl->pipelines->frames[slot];
        retired.volume.reset();
        retired.materials.reset();
    }
    if (!rayScene) {
        Invalidate();
        if (settings.enabled) status.message = rayStats.message;
        return false;
    }
    if (!mImpl) mImpl = std::make_unique<Impl>();
    auto& state = *mImpl;
    if (!state.failure.empty() && resetSequence == state.resetSequence) {
        status.message = state.failure;
        return false;
    }
    try {
        state.failure.clear();
        if (!state.pipelines) state.pipelines = std::make_unique<Pipelines>(window, allocator, frameCount);
        auto& pipelines = *state.pipelines;
        auto& frame = pipelines.frames.at(slot);
        const auto rays = rayScene->LightingInputs();
        state.keys.clear();
        state.keys.reserve(rays.batches.size());
        for (const auto* batch : rays.batches)
            state.keys.push_back({geometry[batch->meshIndex].generation, batch->materialIndex, batch->materialInstance});
        const bool materialChange = !state.materials || state.materials->keys != state.keys;
        if (materialChange) {
            const auto data = BuildDdgiMaterials(rays.batches, geometry, model, textures);
            auto materials = std::make_shared<Materials>();
            materials->keys = state.keys;
            materials->entries = Upload(allocator, data.materials, pipelines.maxStorage);
            materials->texels = Upload(allocator, data.texels, pipelines.maxStorage);
            materials->bytes = data.materials.size() * sizeof(DdgiMaterial) + data.texels.size() * sizeof(std::uint32_t);
            state.materials = std::move(materials);
        }

        // A moving prop at an extremity must not drag the entire cache with it.
        // Refit on scene activation, grid edits or an explicit history reset.
        const bool refit = !state.volume || !settings.autoBounds || !state.autoBounds ||
            state.resetSequence != resetSequence || (state.volume->grid.counts !=
                glm::uvec3(settings.counts[0], settings.counts[1], settings.counts[2]));
        const auto grid = refit ? Fit(settings, rays.batches, model) : state.volume->grid;
        const std::uint32_t layerCount = grid.counts.x * grid.counts.y * grid.counts.z;
        const std::uint32_t count = layerCount * (settings.nearField ? 2u : 1u);
        const std::uint32_t perProbe = std::clamp(settings.raysPerProbe, DdgiSettings::kMinRays, DdgiSettings::kMaxRays);
        const std::uint32_t budget = std::clamp(settings.probesPerFrame, DdgiSettings::kMinBudget, DdgiSettings::kMaxBudget);
        state.updateCount = std::min(count, budget);
        if (settings.nearField) {
            status.nearCount = layerCount;
            const auto fraction = std::clamp(settings.nearBudget, DdgiSettings::kMinNearBudget, DdgiSettings::kMaxNearBudget);
            // On small grids, give unused slots back to the other layer.
            const auto minimum = state.updateCount > layerCount ? state.updateCount - layerCount : 1u;
            status.nearUpdated = std::clamp(std::uint32_t(std::round(fraction * state.updateCount)),
                minimum, std::min(layerCount, state.updateCount - 1u));
        }
        const auto fixedUpdates = state.updateCount - status.nearUpdated;
        const float skyBlend = settings.skyMode == DdgiSkyMode::Ddgi
            ? std::clamp(settings.skyContribution, 0.f, 1.f) : 0.f;
        const bool skyEnabled = skyBlend > 0.f;
        const float skyClamp = std::clamp(settings.skyRadianceClamp,
            DdgiSettings::kMinRadianceClamp, DdgiSettings::kMaxRadianceClamp);
        const VkDeviceSize rayBytes = VkDeviceSize(perProbe) * state.updateCount * 32;
        const bool allocate = !state.volume || state.volume->count != count ||
            state.volume->grid.counts != grid.counts || state.volume->rayBytes < rayBytes ||
            state.volume->skyEnabled != skyEnabled;
        if (allocate) {
            auto volume = std::make_shared<Volume>();
            volume->count = count;
            volume->probeBytes = VkDeviceSize(count) * 64 * 24; // 3 pairs per octahedral texel
            volume->rayBytes = rayBytes;
            volume->placementBytes = sizeof(Counters) + VkDeviceSize(count) * 16;
            volume->skyEnabled = skyEnabled;
            // Binding 17 keeps placement first, then two RGBA16F sky planes
            // and one RGBA16F value per ray. Legacy pays no extra atlas cost.
            if (skyEnabled) volume->placementBytes += VkDeviceSize(count) * 64 * 16 + rayBytes / 4;
            if (volume->probeBytes > pipelines.maxStorage || rayBytes > pipelines.maxStorage ||
                volume->placementBytes > pipelines.maxStorage)
                throw lut::Error("DDGI volume exceeds storage buffer limit");
            volume->probes = lut::create_buffer(allocator, volume->probeBytes,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
            volume->rays = lut::create_buffer(allocator, rayBytes,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
            volume->placements = lut::create_buffer(allocator, volume->placementBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
            // Spread the first updates throughout all three axes and visit every
            // probe once per sweep, including non-power-of-two grids.
            volume->stride = std::max(1u, std::uint32_t(layerCount * 0.61803399));
            while (std::gcd(volume->stride, layerCount) != 1u) ++volume->stride;
            state.volume = std::move(volume);
        }
        auto& volume = *state.volume;
        // Animated emissions and lights converge over the following sweeps.
        // Restarting the cursor on every material change would starve later cells.
        const glm::vec4 feedback{
            settings.multiBounce ? std::clamp(settings.feedback, 0.f, DdgiSettings::kMaxFeedback) : 0.f,
            std::clamp(settings.clearance, DdgiSettings::kMinClearance, DdgiSettings::kMaxClearance),
            settings.relocation ? 1.f : 0.f, settings.classification ? 1.f : 0.f};
        // Changing modes starts a clean comparison. Dragging either slider must
        // leave the scheduler moving through the entire grid, even at low budgets.
        state.clear = allocate || volume.grid != grid || resetSequence != state.resetSequence ||
            state.feedback.z != feedback.z || state.feedback.w != feedback.w ||
            (state.feedback.x > 0.f) != (feedback.x > 0.f);
        const bool geometryChange = volume.tlasBuilds != rayStats.tlasBuilds;
        if (state.clear || geometryChange ||
            (settings.relocation && state.feedback.y != feedback.y)) {
            volume.placementRevision = 1u + volume.placementRevision % 0x7fffffffu;
            volume.tlasBuilds = rayStats.tlasBuilds;
        }
        if (state.clear) {
            volume.valid = volume.cursor = volume.sweep = 0;
            ++state.statsEpoch;
        }
        state.feedback = feedback;
        state.showProbes = settings.showProbes;
        volume.grid = grid;
        state.autoBounds = settings.autoBounds;
        state.resetSequence = resetSequence;
        state.slot = slot;
        state.inputs = inputs;
        state.extent = extent;
        state.composite.flags = {settings.DebugView(), 0, 0, 0};

        Parameters params{};
        params.origin = glm::vec4(grid.origin, std::max(1.f, glm::length(grid.spacing * glm::vec3(grid.counts))));
        if (skyEnabled && (state.clear || geometryChange)) {
            // A small manual volume may lie entirely under a much larger roof.
            // A miss is sky only after the ray has cleared all rigid bounds.
            const auto c = grid.origin + 0.5f * grid.spacing * (glm::vec3(grid.counts) - 1.f);
            const glm::vec3 center(grid.axis.x*c.x - grid.axis.y*c.z, c.y, grid.axis.y*c.x + grid.axis.x*c.z);
            float reach = 0.f;
            for (const auto* batch : rays.batches) {
                const auto& box = batch->bounds;
                if (box.Valid()) reach = std::max(reach, glm::distance(center, box.center) + glm::length(box.halfExtent));
            }
            volume.skyDistance = params.origin.w + reach;
        }
        params.sky = {skyBlend, std::clamp(settings.skyIntensity, 0.f, DdgiSettings::kMaxIntensity),
            skyClamp, volume.skyDistance};
        params.eye = scene.cameraPos;
        params.spacing = glm::vec4(grid.spacing, std::clamp(settings.radianceClamp, 0.1f, 100.f));
        params.counts = glm::uvec4(grid.counts, perProbe);
        const auto lights = std::min(scene.lightCount, 16u);
        params.work = {volume.cursor, volume.stride, volume.sweep, lights};
        params.settings = {std::clamp(settings.hysteresis, 0.f, 0.99f), std::clamp(settings.normalBias, 0.f, 0.5f),
            std::clamp(settings.visibilityPower, 1.f, 6.f), std::clamp(settings.intensity, 0.f, 8.f)};
        params.environment = scene.environment;
        params.basis = glm::vec4(grid.axis, settings.autoBounds ? 0.8f : 0.5f, 0.f);
        params.feedback = feedback;
        params.revision = {volume.placementRevision, 0, fixedUpdates, layerCount};
        if (settings.nearField) {
            const auto scale = std::clamp(settings.nearScale, DdgiSettings::kMinNearScale, DdgiSettings::kMaxNearScale);
            volume.detail.Locate(params, grid, glm::vec3(scene.cameraPos), scale, volume.stride, state.clear, status);
        }
        state.scroll = status.scrolled != 0;
        if (!scene.iblEnabled) params.environment.scalesRotation.x = 0.f;
        std::copy_n(scene.lights, lights, params.lights);
        const bool skyChange = skyEnabled && (volume.skybox != inputs.skybox ||
            volume.skyClamp != skyClamp || volume.skyContribution != skyBlend);
        volume.skybox = inputs.skybox;
        volume.skyClamp = skyClamp;
        volume.skyContribution = skyBlend;
        const bool lightChange = volume.lighting.Update(params) || materialChange || skyChange;
        const auto slowest = settings.nearField ? std::min(fixedUpdates, status.nearUpdated) : fixedUpdates;
        const auto sweepFrames = (layerCount + slowest - 1u) / slowest;
        if (state.clear || !settings.fastResponse) {
            volume.lightFrames = volume.geometryFrames = volume.relightFrames = 0;
        } else {
            if (lightChange) volume.lightFrames = sweepFrames;
            if (geometryChange) volume.geometryFrames = sweepFrames;
            if (volume.lightFrames) { params.revision.y |= 1u; --volume.lightFrames; }
            if (volume.geometryFrames) { params.revision.y |= 2u; --volume.geometryFrames; }
            if (!settings.rapidRelight) volume.relightFrames = 0;
            else if (lightChange) volume.relightFrames = 3 * sweepFrames;
            if (volume.relightFrames) {
                params.shift.w = 1 + (volume.relightFrames - 1) / sweepFrames;
                --volume.relightFrames;
            }
            status.responding = params.revision.y != 0 || params.shift.w != 0;
        }
        auto& convergence = volume.convergence;
        convergence.CheckInputs(settings, inputs.irradiance,
            state.clear || lightChange || geometryChange || state.scroll);
        // The frame fence has signaled. Changes invalidate stale measurements,
        // including ones queued by earlier submissions of this same volume.
        Readback result;
        if (frame.statsEpoch == state.statsEpoch &&
            vmaCopyAllocationToMemory(allocator.allocator, frame.counters.allocation, 0, &result,
                sizeof(Counters) + frame.measured * sizeof(float)) == VK_SUCCESS) {
            volume.lastStats = result.counters;
            status.statsReady = true;
            if (frame.measured && frame.driftEpoch == convergence.epoch && !convergence.sleeping)
                convergence.Observe(result, frame.measured, fixedUpdates, sweepFrames);
        }
        status.driftReady = convergence.sweeps != 0;
        status.drift = convergence.drift;
        status.sleeping = convergence.sleeping;
        status.relocated = volume.lastStats.relocated;
        status.inactive = volume.lastStats.inactive;
        if (status.sleeping) {
            state.updateCount = status.nearUpdated = 0;
            status.nearValid = volume.detail.valid;
            status.statsReady = true;
        } else {
            if (settings.nearField) volume.detail.Schedule(params, status);
            if (status.statsReady) {
                status.rayCount = volume.lastStats.rays;
                status.placementRays = volume.lastStats.placementRays;
            }
            volume.valid = std::min(layerCount, volume.valid + fixedUpdates);
            volume.cursor += fixedUpdates;
            if (volume.cursor >= layerCount) {
                volume.cursor -= layerCount;
                ++volume.sweep;
            }
        }
        frame.statsEpoch = status.sleeping ? 0 : state.statsEpoch;
        frame.driftEpoch = convergence.epoch;
        frame.measured = settings.adaptiveUpdates ? state.updateCount : 0;
        params.ring.w = frame.measured ? 1 : 0;
        Check(vmaCopyMemoryToAllocation(allocator.allocator, &params, frame.parameters.allocation, 0, sizeof(params)),
            "frame upload");
        frame.volume = state.volume;
        frame.materials = state.materials;
        pipelines.Bind(window.device, frame, rays, inputs);
        status.active = true;
        status.probeCount = count;
        status.updated = state.updateCount;
        status.valid = volume.valid + status.nearValid;
        status.bytes = volume.rayBytes + volume.probeBytes + volume.placementBytes + state.materials->bytes +
            frameCount * (sizeof(Parameters) + sizeof(Readback));
        return true;
    } catch (const std::exception& error) {
        Invalidate();
        state.resetSequence = resetSequence;
        state.failure = status.message = error.what();
        return false;
    }
}

bool DdgiRenderer::IndirectOnly() const { return mImpl->composite.flags.x != 0; }

void DdgiRenderer::RecordProbes(VkCommandBuffer cmd, const glm::mat4& viewProjection, FrameGraph* frameGraph) {
    auto& state = *mImpl;
    const auto& pipes = *state.pipelines;
    const auto& frame = pipes.frames[state.slot];
    state.composite.inverseVP = glm::inverse(viewProjection);
    state.viewProjection = viewProjection;
    if (state.updateCount == 0) return;
    FrameGraphCapture graph(frameGraph);
    graph.Pass("DDGI placement", "DDGI");
    // All updates and reads use the same queue. Serialize reuse of the ray
    // scratch and probe atlas without draining the CPU or the whole device.
    Barrier(cmd, kCompute | kFragment | kVertex | kCopy, kRead | kWrite | VK_ACCESS_2_TRANSFER_READ_BIT,
        kCompute | kClear, kRead | kWrite | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    if (state.clear) {
        vkCmdFillBuffer(cmd, state.volume->probes.buffer, 0, VK_WHOLE_SIZE, 0);
        vkCmdFillBuffer(cmd, state.volume->placements.buffer, 0, VK_WHOLE_SIZE, 0);
    } else {
        // Only ray counters are per frame. Relocated and inactive are totals.
        vkCmdFillBuffer(cmd, state.volume->placements.buffer, offsetof(Counters, rays), 8, 0);
    }
    Barrier(cmd, kClear, VK_ACCESS_2_TRANSFER_WRITE_BIT, kCompute | kFragment | kVertex | kCopy,
        kRead | kWrite | VK_ACCESS_2_TRANSFER_READ_BIT);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipes.layout.handle, 0, 1, &frame.set, 0, nullptr);
    if (state.scroll) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipes.scroll.handle);
        vkCmdDispatch(cmd, (state.volume->count / 2 + 63) / 64, 1, 1);
        Barrier(cmd, kCompute, kWrite, kCompute | kVertex | kFragment | kCopy,
            kRead | kWrite | VK_ACCESS_2_TRANSFER_READ_BIT);
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipes.placement.handle);
    vkCmdDispatch(cmd, state.updateCount, 1, 1);
    Barrier(cmd, kCompute, kWrite, kCompute | kVertex | kFragment | kCopy,
        kRead | kWrite | VK_ACCESS_2_TRANSFER_READ_BIT);
    graph.Pass("DDGI trace", "DDGI");
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipes.trace.handle);
    vkCmdDispatch(cmd, state.updateCount, 1, 1);
    // Feedback reads the previous filtered atlas before integration overwrites it.
    Barrier(cmd, kCompute, kRead | kWrite, kCompute, kRead | kWrite);
    graph.Pass("DDGI integrate", "DDGI");
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipes.integrate.handle);
    vkCmdDispatch(cmd, state.updateCount, 1, 1);
    Barrier(cmd, kCompute, kRead | kWrite, kCompute, kRead | kWrite);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipes.filter.handle);
    vkCmdDispatch(cmd, state.updateCount, 1, 1);
    Barrier(cmd, kCompute, kWrite, kFragment | kCopy, kRead | VK_ACCESS_2_TRANSFER_READ_BIT);
    const VkBufferCopy copy{0, 0, sizeof(Counters)};
    vkCmdCopyBuffer(cmd, state.volume->placements.buffer, frame.counters.buffer, 1, &copy);
    if (frame.measured) {
        const VkBufferCopy drift{0, offsetof(Readback, drift), frame.measured * sizeof(float)};
        vkCmdCopyBuffer(cmd, state.volume->rays.buffer, frame.counters.buffer, 1, &drift);
    }
    Barrier(cmd, kCopy, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
}

void DdgiRenderer::RecordComposite(VkCommandBuffer cmd, const ImageAndView& output, bool backdrop, FrameGraph* frameGraph) {
    auto& state = *mImpl;
    const auto& pipes = *state.pipelines;
    const auto& frame = pipes.frames[state.slot];
    FrameGraphCapture graph(frameGraph);
    graph.Pass("DDGI composite", "DDGI");
    graph.Viewport(state.extent);
    for (const auto& input : Images(state.inputs)) graph.Use(input.image, FrameGraph::Access::Sample);
    graph.Use(output.image, FrameGraph::Access::Color);
    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = output.view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo pass{VK_STRUCTURE_TYPE_RENDERING_INFO};
    pass.renderArea.extent = state.extent;
    pass.layerCount = 1;
    pass.colorAttachmentCount = 1;
    pass.pColorAttachments = &color;
    vkCmdBeginRendering(cmd, &pass);
    const VkViewport viewport{0, 0, float(state.extent.width), float(state.extent.height), 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &pass.renderArea);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipes.composite.handle);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipes.layout.handle, 0, 1, &frame.set, 0, nullptr);
    state.composite.flags.y = backdrop ? 1u : 0u;
    vkCmdPushConstants(cmd, pipes.layout.handle, kGraphics, 0, sizeof(Composite), &state.composite);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    if (state.showProbes) {
        const Composite markers{state.viewProjection, {0, 0, state.extent.width, state.extent.height}};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipes.markers.handle);
        vkCmdPushConstants(cmd, pipes.layout.handle, kGraphics, 0, sizeof(markers), &markers);
        vkCmdDraw(cmd, 6, state.volume->count, 0, 0);
    }
    vkCmdEndRendering(cmd);
}

} // namespace engine
