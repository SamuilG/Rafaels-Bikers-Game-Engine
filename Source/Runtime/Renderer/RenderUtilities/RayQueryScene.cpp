#include "RayQueryScene.hpp"
#include "RayInstanceUpdates.hpp"
#include "FullscreenEffectPipeline.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/allocator.hpp"
#include "../../Rhi/vkbuffer.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/synch.hpp"
#include "../../Rhi/vulkan_window.hpp"
#include "../../Scene/RenderBatch.hpp"
#include "../../Scene/model_loader/engine_model.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace engine {
namespace {
using AccelerationHandle = lut::UniqueHandle<VkAccelerationStructureKHR, VkDevice, vkDestroyAccelerationStructureKHR>;
constexpr auto kBuild = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
constexpr auto kCompute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
constexpr auto kFragment = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
constexpr auto kRead = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
constexpr auto kWrite = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
constexpr std::size_t kLargeSceneInstances = 16384;
constexpr VkShaderStageFlags kStages = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

void Check(VkResult result, const char* name) {
    if (result != VK_SUCCESS) throw lut::Error("Ray Query {} failed ({})", name, int(result));
}

void Barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 src, VkAccessFlags2 srcAccess,
             VkPipelineStageFlags2 dst, VkAccessFlags2 dstAccess) {
    VkMemoryBarrier2 memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    memory.srcStageMask = src;
    memory.srcAccessMask = srcAccess;
    memory.dstStageMask = dst;
    memory.dstAccessMask = dstAccess;
    VkDependencyInfo deps{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    deps.memoryBarrierCount = 1;
    deps.pMemoryBarriers = &memory;
    vkCmdPipelineBarrier2(cmd, &deps);
}

VkDeviceAddress Address(VkDevice device, const lut::Buffer& buffer) {
    VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
    info.buffer = buffer.buffer;
    const auto address = vkGetBufferDeviceAddress(device, &info);
    if (!address) throw lut::Error("Ray Query buffer has no device address");
    return address + buffer.offset;
}

struct Parameters {
    glm::mat4 inverseViewProjection;
    glm::vec4 eye;
    glm::uvec4 info;
    VkDeviceAddress cutouts;
};
struct MeshData {
    VkDeviceAddress positions, indices;
    std::uint64_t entity;
    std::uint32_t material, skinVertices;
};
// Buffer references in ray_skin.comp are uvec2. No shaderInt64 feature required.
struct SkinDispatch {
    VkDeviceAddress positions, normals, joints, weights, palette, previous, output;
    std::uint32_t count, boneCount;
};
static_assert(sizeof(SkinDispatch) == 64);
static_assert(offsetof(Parameters, cutouts) == 96 && sizeof(MeshData) == 32);

bool ValidTransform(const glm::mat4& m) {
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row)
            if (!std::isfinite(m[col][row])) return false;
    const float det = glm::determinant(glm::mat3(m));
    return std::isfinite(det) && det != 0.0f;
}

VkTransformMatrixKHR InstanceTransform(const glm::mat4& transform) {
    // Vulkan takes three row vectors. GLM indexes matrices by column.
    VkTransformMatrixKHR result;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col)
            result.matrix[row][col] = transform[col][row];
    return result;
}

bool Masked(const EngineMaterial& m) {
    return !m.alphaBlend && (m.alphaMasked || m.alphaMaskTexture >= 0) && m.alphaCutoff > 0.f;
}

// Bits 0/1 identify rigid and animated surfaces. Bits 2/3 select solid
// casters, 4/5 masked casters. Per-instance opacity allows one opaque BLAS
// to be shared by draws with different material overrides. Legacy queries
// force opaque traversal and leave foliage to the alpha-tested CSM.
bool UpdateMask(VkAccelerationStructureInstanceKHR& instance, const RenderBatch& batch,
                std::span<const EngineMaterial> materials, const LocalShadowExclusion& exclusion) {
    const uint32_t base = batch.isSkinned ? 0x02u : 0x01u;
    uint32_t mask = base, flags = 0;
    if (batch.materialIndex < materials.size()) {
        const auto& m = materials[batch.materialIndex];
        if (Masked(m)) flags = VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR;
        const bool glass = batch.materialInstance && batch.materialInstance->Valid()
            ? batch.materialInstance->properties.transmissionFactor > 0.f : m.refractive;
        if (batch.castShadow && !batch.mainViewOnly && !glass && !m.alphaBlend)
            mask |= base << (m.alphaMaskTexture >= 0 ? 4 : 2);
    }
    mask = exclusion.CasterBits(mask, batch.entityId, batch.attachedEntityId, batch.compoundBodyID);
    if (instance.mask == mask && instance.flags == flags) return false;
    instance.mask = mask;
    instance.flags = flags;
    return true;
}

struct Acceleration {
    lut::Buffer storage;
    AccelerationHandle object;
    VkDeviceAddress address{};
    VkDeviceSize bytes{}, buildScratch{}, updateScratch{};
};

// Transform updates share immutable geometry with all in-flight frames.
struct MeshTable {
    std::unordered_map<std::uint64_t, std::shared_ptr<Acceleration>> bottom;
    lut::Buffer meshes;
    std::uint64_t triangles{}, bytes{};
};

struct SkinMesh {
    lut::Buffer vertices;
    Acceleration bottom;
    VkDeviceAddress positions{};
    std::vector<glm::mat4> palette;
    bool moving{}, attributesValid{};
};

// Dynamic worlds never cross frame slots. Only their immutable rigid prefix
// is shared. Each mesh owns its pose, even when two actors reuse the same GLB.
struct Animated {
    std::vector<SkinMesh> parts;
    // The rigid prefix is already in the per-slot upload after the first build.
    std::uint64_t uploadedSequence{};
    std::vector<VkAccelerationStructureInstanceKHR> skinInstances;
    lut::Buffer meshes, previous;
    VkDeviceAddress previousAddress{};
    std::uint64_t layout{}, bytes{};
    bool refit{};
};

struct World {
    std::shared_ptr<const MeshTable> table;
    std::unique_ptr<Animated> animated;
    Acceleration top;
    std::uint64_t rigidSequence{};
    bool rigidRefit{};
    VkBuffer MeshBuffer() const { return animated ? animated->meshes.buffer : table->meshes.buffer; }
};

struct BuildJob {
    VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    VkAccelerationStructureBuildRangeInfoKHR range{};
    VkAccelerationStructureBuildGeometryInfoKHR Info() const {
        VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
        info.type = geometry.geometryType == VK_GEOMETRY_TYPE_INSTANCES_KHR
            ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        info.flags = dynamic ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR :
            VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        if (allowUpdate) info.flags |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
        if (lowMemory) info.flags |= VK_BUILD_ACCELERATION_STRUCTURE_LOW_MEMORY_BIT_KHR;
        info.mode = update ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        if (update) info.srcAccelerationStructure = destination;
        info.geometryCount = 1;
        info.pGeometries = &geometry;
        info.dstAccelerationStructure = destination;
        return info;
    }
    VkAccelerationStructureKHR destination{};
    VkDeviceSize scratchOffset{};
    bool dynamic{}, allowUpdate{}, update{}, lowMemory{};
};

BuildJob TriangleJob(const RayQueryGeometry& input, VkDeviceAddress positions) {
    BuildJob job;
    job.geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    job.geometry.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    auto& triangles = job.geometry.geometry.triangles;
    triangles = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
    triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    triangles.vertexData.deviceAddress = positions;
    triangles.vertexStride = 3 * sizeof(float);
    triangles.maxVertex = input.vertexCount - 1;
    triangles.indexType = VK_INDEX_TYPE_UINT32;
    triangles.indexData.deviceAddress = input.indices;
    job.range.primitiveCount = input.indexCount / 3;
    return job;
}

// Build inputs and scratch are owned by the slot until its fence signals.
struct Build {
    static constexpr std::size_t kBatchSize = 256;
    static constexpr VkDeviceSize kScratchBudget = 16 * 1024 * 1024;
    lut::Buffer instances, scratch;
    VkDeviceSize alignment{}, usedScratch{}, maxScratch{};
    VkDeviceSize instanceBytes{}, scratchBytes{}, uploaded{};
    VkDeviceAddress scratchAddress{};
    std::vector<BuildJob> jobs;
    std::vector<SkinDispatch> skins;

    void Top(VkDevice, const lut::Allocator&, World&, std::span<const VkAccelerationStructureInstanceKHR>,
             const RayInstanceUpdates::Ranges* changed = nullptr);

    void Begin(VkDeviceSize align) {
        alignment = align;
        usedScratch = maxScratch = uploaded = 0;
        jobs.clear();
        skins.clear();
    }

    void Add(VkDevice device, const lut::Allocator& allocator, Acceleration& result, BuildJob job) {
        const auto info = job.Info();
        if (!result.object.handle) {
            VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
            vkGetAccelerationStructureBuildSizesKHR(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
                &info, &job.range.primitiveCount, &sizes);
            result.buildScratch = sizes.buildScratchSize;
            result.updateScratch = sizes.updateScratchSize;
            result.bytes = sizes.accelerationStructureSize;
            // Large in-place refits touch the same per-slot TLAS on every
            // turn. Keep its allocation separate from cold scene resources.
            const bool largeTop = job.dynamic && info.type == VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR &&
                job.range.primitiveCount >= kLargeSceneInstances;
            result.storage = lut::create_buffer(allocator, result.bytes, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, largeTop ? VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT : 0,
                VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
            VkAccelerationStructureCreateInfoKHR create{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
            create.type = info.type;
            create.size = result.bytes;
            create.buffer = result.storage.buffer;
            Check(vkCreateAccelerationStructureKHR(device, &create, nullptr, &job.destination), "create AS");
            result.object = AccelerationHandle(device, job.destination);
            VkAccelerationStructureDeviceAddressInfoKHR address{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
            address.accelerationStructure = job.destination;
            result.address = vkGetAccelerationStructureDeviceAddressKHR(device, &address);
            if (!result.address) throw lut::Error("Ray Query AS has no device address");
        } else {
            job.destination = result.object.handle;
            job.update = job.allowUpdate;
        }
        const auto scratchSize = job.update ? result.updateScratch : result.buildScratch;
        // Independent BLAS builds can run together when their scratch ranges
        // are disjoint. The TLAS always starts a new batch after all BLAS.
        const auto next = (usedScratch + alignment - 1) & ~(alignment - 1);
        if (info.type == VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR &&
            (jobs.empty() || jobs.back().dynamic == job.dynamic) && next + scratchSize <= kScratchBudget)
            job.scratchOffset = next;
        usedScratch = job.scratchOffset + scratchSize;
        maxScratch = std::max(maxScratch, usedScratch);
        jobs.push_back(job);
    }

    void Record(VkCommandBuffer cmd, FrameGraphCapture& graph, VkPipeline skin, VkPipelineLayout layout) const {
        if (!skins.empty()) {
            graph.Pass("Ray Query skinning", "Ray Query");
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, skin);
            for (const auto& task : skins) {
                vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(task), &task);
                vkCmdDispatch(cmd, (task.count + 127) / 128, 1, 1);
            }
            // BLAS vertex input reads are shader reads at the AS build stage.
            // The hit shader also reads the normal and motion streams directly.
            Barrier(cmd, kCompute, VK_ACCESS_2_SHADER_WRITE_BIT, kBuild | kCompute | kFragment, VK_ACCESS_2_SHADER_READ_BIT);
        }
        std::array<VkAccelerationStructureBuildGeometryInfoKHR, kBatchSize> infos;
        std::array<const VkAccelerationStructureBuildRangeInfoKHR*, kBatchSize> ranges;
        for (std::size_t i = 0; i < jobs.size();) {
            if (jobs[i].geometry.geometryType == VK_GEOMETRY_TYPE_INSTANCES_KHR)
                graph.Pass("Ray Query build TLAS", "Ray Query");
            else if (!i || jobs[i].dynamic != jobs[i-1].dynamic)
                graph.Pass(jobs[i].dynamic ? "Ray Query build skinned BLAS" : "Ray Query build BLAS", "Ray Query");
            std::uint32_t count = 0;
            do {
                const auto& job = jobs[i++];
                infos[count] = job.Info();
                infos[count].scratchData.deviceAddress = scratchAddress + job.scratchOffset;
                ranges[count++] = &job.range;
            } while (i < jobs.size() && count < kBatchSize && jobs[i].scratchOffset != 0);
            vkCmdBuildAccelerationStructuresKHR(cmd, count, infos.data(), ranges.data());
            // Protect scratch reuse and publish completed structures before
            // any dependent TLAS build or ray traversal on the same queue.
            Barrier(cmd, kBuild, kRead | kWrite, kBuild | kCompute | kFragment, kRead | kWrite);
        }
    }
};

struct Masks;
struct Frame {
    std::shared_ptr<World> world;
    std::shared_ptr<const Masks> masks;
    std::unique_ptr<Build> build;
    lut::Buffer pixels;
    VkExtent2D extent{};
    VkDescriptorSet set{};
};
} // namespace

#include "RayQueryCutouts.inl"

struct RayQueryScene::Impl {
    VkPhysicalDeviceAccelerationStructurePropertiesKHR limits{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
    VkDeviceSize maxStorage{};
    VkFormat format{};
    lut::DescriptorSetLayout bindings;
    lut::PipelineLayout layout;
    lut::Pipeline trace, display;
    lut::PipelineLayout skinLayout;
    lut::Pipeline skin;
    lut::DescriptorPool pool;
    std::vector<Frame> frames;
    std::shared_ptr<World> current;
    std::shared_ptr<const Masks> masks;
    std::string maskFailure;
    bool rigidCutoutsChanged{};
    // CPU template only. Each submitted TLAS gets its own instance upload.
    std::vector<VkAccelerationStructureInstanceKHR> instances;
    std::vector<std::uint32_t> instanceIndices;
    RayInstanceUpdates instanceUpdates;
    const RenderBatch* source{};
    std::uint64_t sequence{}, geometryRevision{};
    std::span<const EngineMaterial> materials;
    bool layoutChanged{}, materialsChanged{}, maskChanged{}, rigidRefitFailed{};
    LocalShadowExclusion exclusion{};
    std::size_t slot{};
    std::vector<const RenderBatch*> batches, moved;
    glm::uvec4 movedRigidHits{};
    std::vector<RenderBatch> selected;
    std::vector<glm::mat4> lastBones;
    std::vector<const RenderBatch*> reflected;
    std::uint64_t skinLayoutId{}, changedPoses{}, skinCasters{}, maskedSkinCasters{};
    bool skinChanged{}, skinMaterialsChanged{};
    std::string skinFailure;
    Parameters params{};
    std::string failure;

    void Initialize(const lut::VulkanWindow&, std::size_t count);
    void UpdateInstances(std::span<const RayQueryGeometry>, std::span<const RenderBatch>,
        const RigidBatchChanges&, std::uint64_t revision, LocalShadowExclusion nextExclusion);
    std::shared_ptr<MeshTable> CreateMeshTable(VkDevice, const lut::Allocator&, std::span<const RayQueryGeometry>, Build&);
    void PrepareSkins(VkDevice, const lut::Allocator&, Frame&, const Skins&, std::span<const RayQueryGeometry>,
        std::shared_ptr<const MeshTable>, RayQueryStatistics&);
    void Bind(VkDevice, const lut::Allocator&, Frame&, VkExtent2D);
};

static lut::Pipeline ComputePipeline(VkDevice device, VkPipelineLayout rawLayout, const char* path) {
    const auto code = lut::load_file_u32(path);
    VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module.codeSize = code.size() * sizeof(std::uint32_t);
    module.pCode = code.data();
    VkShaderModule shader{};
    Check(vkCreateShaderModule(device, &module, nullptr, &shader), "shader");
    const lut::UniqueHandle<VkShaderModule, VkDevice, vkDestroyShaderModule> owner(device, shader);
    VkComputePipelineCreateInfo compute{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    compute.layout = rawLayout;
    compute.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
        VK_SHADER_STAGE_COMPUTE_BIT, shader, "main"};
    VkPipeline pipeline{};
    Check(vkCreateComputePipelines(device, {}, 1, &compute, nullptr, &pipeline), "compute pipeline");
    return lut::Pipeline(device, pipeline);
}

void RayQueryScene::Impl::Initialize(const lut::VulkanWindow& window, std::size_t count) {
    const auto device = window.device;
    VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    props.pNext = &limits;
    vkGetPhysicalDeviceProperties2(window.physicalDevice, &props);
    maxStorage = props.properties.limits.maxStorageBufferRange;
    constexpr VkDescriptorSetLayoutBinding entries[]{
        {0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, kStages, nullptr}
    };
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = std::size(entries);
    setInfo.pBindings = entries;
    VkDescriptorSetLayout setLayout{};
    Check(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &setLayout), "bindings");
    bindings = lut::DescriptorSetLayout(device, setLayout);

    const VkPushConstantRange range{kStages, 0, sizeof(Parameters)};
    VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    info.setLayoutCount = 1;
    info.pSetLayouts = &setLayout;
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &range;
    VkPipelineLayout rawLayout{};
    Check(vkCreatePipelineLayout(device, &info, nullptr, &rawLayout), "pipeline layout");
    layout = lut::PipelineLayout(device, rawLayout);

    trace = ComputePipeline(device, rawLayout, "Assets/Shaders/spirv/ray_query.comp.spv");

    const auto n = static_cast<std::uint32_t>(count);
    const VkDescriptorPoolSize sizes[]{
        {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, n}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * n}
    };
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = n;
    poolInfo.poolSizeCount = std::size(sizes);
    poolInfo.pPoolSizes = sizes;
    VkDescriptorPool rawPool{};
    Check(vkCreateDescriptorPool(device, &poolInfo, nullptr, &rawPool), "descriptor pool");
    pool = lut::DescriptorPool(device, rawPool);
    // A failed allocation must leave the whole set of frames uninitialized for retry.
    std::vector<Frame> pending(count);
    for (auto& frame : pending) frame.set = lut::alloc_desc_set(window, rawPool, setLayout);
    frames = std::move(pending);
}

void RayQueryScene::Impl::UpdateInstances(std::span<const RayQueryGeometry> geometry,
    std::span<const RenderBatch> candidates, const RigidBatchChanges& changes, std::uint64_t revision, LocalShadowExclusion nextExclusion) {
    layoutChanged = !current || changes.layoutChanged || !changes.sequence || sequence + 1 != changes.sequence ||
        revision != geometryRevision || source != candidates.data() || candidates.size() != instanceIndices.size();
    source = candidates.data();
    sequence = changes.sequence;
    geometryRevision = revision;
    moved.clear();
    movedRigidHits = glm::uvec4(0);
    if (!layoutChanged) {
        for (const auto slot : changes.moved) {
            const auto& batch = candidates[slot];
            const auto index = instanceIndices[slot];
            // A singular transform entering or leaving the ray scene changes
            // the compact instance indices used for mesh and material lookup.
            if (index == UINT32_MAX || !ValidTransform(batch.transform)) {
                layoutChanged = true;
                break;
            }
            const auto transform = InstanceTransform(batch.transform);
            if (std::memcmp(&instances[index].transform, &transform, sizeof(transform))) {
                instances[index].transform = transform;
                instanceUpdates.Mark(index, sequence);
                movedRigidHits[(index >> 5u) & 3u] |= 1u << (index & 31u);
            }
            moved.push_back(&batch);
        }
    }
    const bool relink = exclusion != nextExclusion;
    exclusion = nextExclusion;
    materialsChanged = layoutChanged || changes.materialsChanged;
    maskChanged = false;
    if (!layoutChanged) {
        // A material override can change opacity without moving a single vertex.
        if (materialsChanged || relink) for (size_t i = 0; i < batches.size(); ++i) {
            if (UpdateMask(instances[i], *batches[i], materials, exclusion)) {
                maskChanged = true;
                instanceUpdates.Mark(static_cast<std::uint32_t>(i), sequence);
            }
        }
        return;
    }

    moved.clear();
    batches.clear();
    batches.reserve(candidates.size());
    instanceIndices.assign(candidates.size(), UINT32_MAX);
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const auto& batch = candidates[i];
        if (batch.isSkinned || batch.isPortalClone || batch.meshIndex >= geometry.size() ||
            !geometry[batch.meshIndex].generation || !ValidTransform(batch.transform)) continue;
        instanceIndices[i] = static_cast<std::uint32_t>(batches.size());
        batches.push_back(&batch);
    }
}

std::shared_ptr<MeshTable> RayQueryScene::Impl::CreateMeshTable(VkDevice device, const lut::Allocator& allocator,
    std::span<const RayQueryGeometry> geometry, Build& build) {
    if (batches.size() > limits.maxInstanceCount || batches.size() > (1u << 24) ||
        batches.size() * sizeof(MeshData) > maxStorage)
        throw lut::Error("Ray Query instance limit exceeded");

    auto table = std::make_shared<MeshTable>();
    table->bottom.reserve(std::min(batches.size(), geometry.size()));
    // Keep hidden meshes warm only while their original upload generation exists.
    if (current) {
        const auto& previous = current->table->bottom;
        for (const auto& mesh : geometry) {
            if (const auto it = previous.find(mesh.generation); it != previous.end())
                table->bottom.emplace(it->first, it->second);
        }
    }
    std::vector<MeshData> meshes;
    instances.clear();
    instanceUpdates.Reset(static_cast<std::uint32_t>(batches.size()));
    instances.reserve(batches.size());
    meshes.reserve(batches.size());
    for (const auto* batch : batches) {
        const auto& input = geometry[batch->meshIndex];
        auto& bottom = table->bottom[input.generation];
        if (!bottom) {
            auto job = TriangleJob(input, input.positions);
            // Keep room for the in-flight TLAS and the raster targets. A
            // large city can otherwise exhaust the local heap at 1080p.
            // Use the same flags for the size query and the actual build.
            job.lowMemory = batches.size() >= kLargeSceneInstances;
            if (job.range.primitiveCount > limits.maxPrimitiveCount)
                throw lut::Error("Ray Query primitive limit exceeded");
            bottom = std::make_shared<Acceleration>();
            build.Add(device, allocator, *bottom, job);
        }
        VkAccelerationStructureInstanceKHR instance{};
        instance.transform = InstanceTransform(batch->transform);
        instance.instanceCustomIndex = static_cast<std::uint32_t>(meshes.size());
        UpdateMask(instance, *batch, materials, exclusion);
        instance.accelerationStructureReference = bottom->address;
        instances.push_back(instance);
        meshes.push_back({input.positions, input.indices, batch->entityId, batch->materialIndex, 0});
        table->triangles += input.indexCount / 3;
    }
    constexpr auto hostWrite = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
    const auto meshBytes = meshes.size() * sizeof(MeshData);
    if (meshBytes) {
        table->meshes = lut::create_buffer(allocator, meshBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, hostWrite);
        Check(vmaCopyMemoryToAllocation(allocator.allocator, meshes.data(), table->meshes.allocation,
            0, meshBytes), "mesh table upload");
    }
    for (const auto& entry : table->bottom) table->bytes += entry.second->bytes;
    return table;
}

void Build::Top(VkDevice device, const lut::Allocator& allocator, World& world,
    std::span<const VkAccelerationStructureInstanceKHR> rigid, const RayInstanceUpdates::Ranges* changed) {
    using Instances = std::span<const VkAccelerationStructureInstanceKHR>;
    const auto actors = world.animated ? Instances(world.animated->skinInstances) : Instances{};
    const auto required = rigid.size_bytes() + actors.size_bytes() + 15;
    constexpr auto hostWrite = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
    // Inline VkAccelerationStructureInstanceKHR arrays need a 16-byte device address.
    if (instanceBytes < required) {
        instanceBytes = required;
        instances = lut::create_buffer(allocator, instanceBytes, VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
            VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, hostWrite);
        changed = nullptr;
    }
    const auto base = Address(device, instances);
    const auto offset = (16 - base % 16) % 16;
    const auto upload = [&](std::size_t start, Instances data) {
        if (data.empty()) return;
        Check(vmaCopyMemoryToAllocation(allocator.allocator, data.data(), instances.allocation,
            offset + start * sizeof(VkAccelerationStructureInstanceKHR), data.size_bytes()), "instance upload");
        uploaded += data.size_bytes();
    };
    if (!changed) upload(0, rigid);
    else for (std::uint32_t i = 0; i < changed->size; ++i) {
        const auto [first, count] = changed->writes[i];
        upload(first, rigid.subspan(first, count));
    }
    // At most 64 draws. Always refresh this small suffix when rebuilding or
    // refitting the dynamic TLAS, including the deformation-only case.
    upload(rigid.size(), actors);
    BuildJob top;
    top.geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    auto& data = top.geometry.geometry.instances;
    data = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
    data.data.deviceAddress = base + offset;
    top.range.primitiveCount = static_cast<std::uint32_t>(rigid.size() + actors.size());
    top.dynamic = world.animated != nullptr || world.rigidRefit;
    top.allowUpdate = world.animated ? world.animated->refit : world.rigidRefit;
    Add(device, allocator, world.top, top);
    if (scratchBytes < maxScratch + alignment || scratchBytes > 4 * (maxScratch + alignment)) {
        scratchBytes = maxScratch + alignment;
        scratch = lut::create_buffer(allocator, scratchBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
        scratchAddress = (Address(device, scratch) + alignment - 1) & ~(alignment - 1);
    }
}

#include "RayQuerySkinning.inl"

void RayQueryScene::Impl::Bind(VkDevice device, const lut::Allocator& allocator, Frame& frame, VkExtent2D extent) {
    if (frame.extent.width != extent.width || frame.extent.height != extent.height) {
        const VkDeviceSize size = VkDeviceSize(extent.width) * extent.height * sizeof(std::uint32_t);
        if (size > maxStorage) throw lut::Error("Ray Query viewport exceeds storage buffer limit");
        frame.pixels = lut::create_buffer(allocator, size, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
        frame.extent = extent;
    } else if (frame.world == current) return;

    frame.world = current;
    VkWriteDescriptorSetAccelerationStructureKHR top{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    top.accelerationStructureCount = 1;
    top.pAccelerationStructures = &current->top.object.handle;
    const VkDescriptorBufferInfo meshes{current->MeshBuffer(), 0, VK_WHOLE_SIZE};
    const VkDescriptorBufferInfo pixels{frame.pixels.buffer, 0, VK_WHOLE_SIZE};
    const VkWriteDescriptorSet writes[]{
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, &top, frame.set, 0, 0, 1, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.set, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &meshes},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, frame.set, 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &pixels}
    };
    vkUpdateDescriptorSets(device, std::size(writes), writes, 0, nullptr);
}

RayQueryScene::RayQueryScene() = default;
RayQueryScene::~RayQueryScene() = default;
void RayQueryScene::Shutdown() { mImpl.reset(); }

void RayQueryScene::Invalidate() {
    if (mImpl) {
        mImpl->current.reset();
        mImpl->masks.reset();
        mImpl->maskFailure.clear();
        mImpl->failure.clear();
        mImpl->skinFailure.clear();
        mImpl->rigidRefitFailed = false;
        mImpl->selected.clear();
        mImpl->lastBones.clear();
    }
}

bool RayQueryScene::Prepare(const lut::VulkanWindow& window, const lut::Allocator& allocator,
    std::size_t slot, std::size_t frameCount, std::span<const RayQueryGeometry> geometry,
    std::span<const RenderBatch> candidates, std::span<const EngineMaterial> materials, VkExtent2D extent, RayQueryView mode,
    const glm::mat4& viewProjection, glm::vec3 eye, RayQueryStatistics& stats, bool forLighting,
    const RigidBatchChanges& changes, std::uint64_t geometryRevision, const Skins& skins,
    bool alphaTest, std::span<const RayAlphaSource> alphaMaps, LocalShadowExclusion exclusion) {
    const auto releaseSlot = [&] {
        if (!mImpl || slot >= mImpl->frames.size()) return;
        auto& frame = mImpl->frames[slot];
        frame.world.reset();
        frame.masks.reset();
        frame.build.reset();
        frame.pixels = {};
        frame.extent = {};
    };
    stats.active = false;
    stats.blasCount = stats.instanceCount = stats.skippedCount = 0;
    stats.triangleCount = stats.bytes = stats.tlasUploadBytes = 0;
    stats.skinnedInstances = stats.skinnedTriangles = stats.skippedSkins = 0;
    stats.skinnedBytes = 0;
    stats.cutoutInstances = stats.cutoutMaps = 0;
    stats.cutoutBytes = 0;
    stats.cutoutMessage.clear();
    stats.skinMessage.clear();
    stats.message.clear();
    if (!window.rayQueryEnabled || (mode == RayQueryView::Off && !forLighting) || !extent.width || !extent.height) {
        Invalidate();
        releaseSlot();
        return false;
    }
    if (!mImpl) mImpl = std::make_unique<Impl>();
    auto& impl = *mImpl;
    if (!impl.failure.empty()) {
        stats.message = impl.failure;
        releaseSlot();
        return false;
    }
    try {
        if (impl.frames.empty()) impl.Initialize(window, frameCount);
        // Swapchain format changes already wait for the rendering queue in RenderSystem.
        if (mode != RayQueryView::Off && impl.format != window.swapchainFormat) {
            impl.display = CreateFullscreenEffectPipeline(window, impl.layout.handle,
                "Assets/Shaders/spirv/ray_query_display.frag.spv", window.swapchainFormat);
            impl.format = window.swapchainFormat;
        }
        impl.slot = slot;
        auto& frame = impl.frames.at(slot);
        impl.materials = materials;
        impl.UpdateInstances(geometry, candidates, changes, geometryRevision, exclusion);
        stats.skippedCount = static_cast<std::uint32_t>(candidates.size() - impl.batches.size());
        const bool rigidDirty = impl.layoutChanged || !impl.moved.empty();
        const bool hadSkins = impl.current && impl.current->animated;
        if (skins.draws.empty()) impl.skinFailure.clear();
        const bool trySkin = !skins.draws.empty() && impl.skinFailure.empty();
        if (impl.layoutChanged || !skins.refitTlas) impl.rigidRefitFailed = false;
        const bool refitRigid = skins.refitTlas && !impl.rigidRefitFailed && impl.batches.size() >= kLargeSceneInstances;
        // Release old upload and scratch allocations as each slot retires
        // after a scene change, including switches between animated scenes.
        const bool sameTable = !impl.layoutChanged && frame.build && frame.world && frame.world->table == impl.current->table;
        const bool reuseAnimated = trySkin && sameTable && frame.world->animated;
        // Idle frames can share the latest TLAS. Only write in place when
        // no other flight slot is still traversing this slot's world.
        const bool reuseRigid = !trySkin && refitRigid && sameTable && frame.world->rigidRefit &&
            (rigidDirty || impl.maskChanged) &&
            std::none_of(impl.frames.begin(), impl.frames.end(), [&](const Frame& other) {
                return &other != &frame && other.world == frame.world;
            });
        if (!reuseRigid && !reuseAnimated) frame.build.reset();
        impl.changedPoses = impl.skinCasters = impl.maskedSkinCasters = 0;
        impl.skinChanged = false;
        impl.skinMaterialsChanged = false;
        if (rigidDirty || impl.maskChanged || hadSkins || trySkin) {
            if (!frame.build) frame.build = std::make_unique<Build>();
            auto& build = *frame.build;
            build.Begin(impl.limits.minAccelerationStructureScratchOffsetAlignment);
            const auto table = impl.layoutChanged ? impl.CreateMeshTable(window.device, allocator, geometry, build)
                                                  : impl.current->table;
            if (trySkin) {
                const auto rigidJobs = build.jobs.size();
                try {
                    impl.PrepareSkins(window.device, allocator, frame, skins, geometry, table, stats);
                } catch (const std::exception& error) {
                    // Keep new rigid uploads and their pending build jobs alive.
                    // A missing optional shader or dynamic allocation can be retried by toggling.
                    build.jobs.resize(rigidJobs);
                    build.skins.clear();
                    build.scratchBytes = build.instanceBytes = 0;
                    impl.skinFailure = std::string("Using rigid ray geometry. ") + error.what();
                    stats.skinnedInstances = stats.skinnedTriangles = 0;
                }
            }
            if (!stats.skinnedInstances) {
                impl.skinChanged = hadSkins;
                impl.selected.clear();
                impl.lastBones.clear();
                if (!impl.batches.empty() && (rigidDirty || impl.maskChanged || hadSkins)) {
                    auto next = reuseRigid ? frame.world : std::make_shared<World>();
                    next->table = table;
                    next->rigidRefit = refitRigid;
                    // Include edits made during every intervening submission.
                    const auto pages = impl.instanceUpdates.Since(next->rigidSequence);
                    const auto rigidJobs = build.jobs.size();
                    const auto rigidScratch = build.maxScratch;
                    try {
                        if (!reuseRigid || pages.size)
                            build.Top(window.device, allocator, *next, impl.instances, reuseRigid ? &pages : nullptr);
                    } catch (const std::exception&) {
                        if (!refitRigid) throw;
                        // ALLOW_UPDATE can need a larger allocation. Keep pending
                        // BLAS jobs and retry with the original build-only path.
                        impl.rigidRefitFailed = true;
                        build.jobs.resize(rigidJobs);
                        build.maxScratch = rigidScratch;
                        build.scratchBytes = build.instanceBytes = build.uploaded = 0;
                        build.scratch = {};
                        build.instances = {};
                        next = std::make_shared<World>();
                        next->table = table;
                        build.Top(window.device, allocator, *next, impl.instances);
                    }
                    next->rigidSequence = impl.sequence;
                    impl.current = std::move(next);
                } else frame.build.reset();
            }
        }
        stats.skinMessage = impl.skinFailure;
        if (impl.batches.empty() && !stats.skinnedInstances) {
            Invalidate();
            releaseSlot();
            stats.message = "No eligible ray query meshes.";
            return false;
        }
        if (rigidDirty) ++stats.rigidRevision;

        // Alpha records contain no transforms or deformed vertex addresses.
        // A pose-only BLAS refit can reuse them across every flight slot.
        auto previous = impl.masks;
        if (!alphaTest) {
            impl.masks.reset();
            impl.maskFailure.clear();
        } else if ((!previous && impl.maskFailure.empty()) || impl.materialsChanged ||
                   impl.skinChanged || impl.skinMaterialsChanged) {
            try {
                auto next = std::make_shared<Masks>();
                next->Build(window.device, allocator, previous.get(),
                    stats.skinnedInstances ? impl.reflected : impl.batches, materials, geometry, alphaMaps);
                impl.masks = std::move(next);
                impl.maskFailure.clear();
            } catch (const std::exception& error) {
                impl.masks.reset();
                impl.maskFailure = std::string("Using legacy ray opacity. ") + error.what();
            }
        }
        impl.rigidCutoutsChanged = previous != impl.masks && (previous && impl.masks
            ? previous->rigid != impl.masks->rigid
            : !(previous ? previous : impl.masks)->rigid.empty());
        frame.masks = impl.masks;
        stats.cutoutMessage = impl.maskFailure;
        if (impl.masks) {
            stats.cutoutInstances = impl.masks->count;
            stats.cutoutMaps = static_cast<std::uint32_t>(impl.masks->images.size());
            stats.cutoutBytes = impl.masks->bytes;
        }
        if (mode != RayQueryView::Off) {
            impl.Bind(window.device, allocator, frame, extent);
        } else {
            frame.world = impl.current;
            frame.pixels = {};
            frame.extent = {};
        }
        impl.params = {glm::inverse(viewProjection), glm::vec4(eye, 1.0f),
            {extent.width, extent.height, static_cast<std::uint32_t>(mode), 0},
            impl.masks ? impl.masks->address : 0};
        stats.active = true;
        const auto& table = *impl.current->table;
        stats.blasCount = static_cast<std::uint32_t>(table.bottom.size()) + stats.skinnedInstances;
        stats.instanceCount = static_cast<std::uint32_t>(impl.batches.size()) + stats.skinnedInstances;
        stats.triangleCount = table.triangles + stats.skinnedTriangles;
        stats.bytes = table.bytes + impl.current->top.bytes;
        if (impl.current->animated)
            for (const auto& part : impl.current->animated->parts) stats.bytes += part.bottom.bytes;
        for (const auto& f : impl.frames) {
            if (f.world && f.world->animated && f.build)
                stats.skinnedBytes += f.world->animated->bytes + f.world->top.bytes +
                    f.build->instanceBytes + f.build->scratchBytes;
        }
        if (frame.build) stats.tlasUploadBytes = frame.build->uploaded;
        if (frame.build) for (const auto& job : frame.build->jobs) {
            const bool top = job.geometry.geometryType == VK_GEOMETRY_TYPE_INSTANCES_KHR;
            if (top) ++(job.update ? stats.tlasUpdates : stats.tlasBuilds);
            else ++(job.update ? stats.blasUpdates : stats.blasBuilds);
        }
        return true;
    } catch (const std::exception& error) {
        // Leave the normal renderer usable. Toggle Off and back on to retry.
        impl.current.reset();
        releaseSlot();
        impl.failure = stats.message = error.what();
        return false;
    }
}

RayQueryScene::Inputs RayQueryScene::LightingInputs() const {
    Inputs inputs{mImpl->current->top.object.handle, mImpl->current->table->meshes.buffer, mImpl->batches,
        mImpl->moved, mImpl->layoutChanged, mImpl->materialsChanged};
    inputs.cutouts = mImpl->params.cutouts;
    inputs.rigidCutoutsChanged = mImpl->rigidCutoutsChanged;
    inputs.movedRigidHits = mImpl->movedRigidHits;
    return inputs;
}

RayQueryScene::Inputs RayQueryScene::SurfaceInputs() const {
    auto inputs = LightingInputs();
    if (mImpl->current->animated) {
        inputs.meshes = mImpl->current->MeshBuffer();
        inputs.batches = mImpl->reflected;
        inputs.skinnedCount = static_cast<std::uint32_t>(mImpl->selected.size());
        inputs.changedPoses = mImpl->changedPoses;
        inputs.skinCasters = mImpl->skinCasters | (inputs.cutouts ? mImpl->maskedSkinCasters : 0);
        inputs.bones = mImpl->lastBones;
    }
    inputs.layoutChanged |= mImpl->skinChanged;
    inputs.materialsChanged |= mImpl->skinChanged || mImpl->skinMaterialsChanged;
    return inputs;
}

bool RayQueryScene::DebugView() const { return mImpl->params.info.z != 0; }

void RayQueryScene::RecordBuild(VkCommandBuffer cmd, FrameGraph* frameGraph) {
    const auto& build = mImpl->frames[mImpl->slot].build;
    FrameGraphCapture graph(frameGraph);
    if (build) build->Record(cmd, graph, mImpl->skin.handle, mImpl->skinLayout.handle);
}

void RayQueryScene::Record(VkCommandBuffer cmd, VkImage image, VkImageView view, FrameGraph* frameGraph) {
    const auto& impl = *mImpl;
    const auto& frame = impl.frames[impl.slot];
    const auto size = frame.extent;
    FrameGraphCapture graph(frameGraph);

    graph.Pass("Ray Query trace", "Ray Query");
    graph.Viewport(size);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, impl.trace.handle);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, impl.layout.handle, 0, 1, &frame.set, 0, nullptr);
    vkCmdPushConstants(cmd, impl.layout.handle, kStages, 0, sizeof(Parameters), &impl.params);
    vkCmdDispatch(cmd, (size.width + 7) / 8, (size.height + 7) / 8, 1);
    Barrier(cmd, kCompute, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, kFragment, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);

    graph.Pass("Ray Query display", "Ray Query");
    graph.Viewport(size);
    graph.Use(image, FrameGraph::Access::Color);
    lut::image_barrier(cmd, image,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1});

    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo pass{VK_STRUCTURE_TYPE_RENDERING_INFO};
    pass.renderArea.extent = size;
    pass.layerCount = 1;
    pass.colorAttachmentCount = 1;
    pass.pColorAttachments = &color;
    vkCmdBeginRendering(cmd, &pass);
    const VkViewport viewport{0, 0, float(size.width), float(size.height), 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &pass.renderArea);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, impl.display.handle);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, impl.layout.handle, 0, 1, &frame.set, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRendering(cmd);
}

} // namespace engine
