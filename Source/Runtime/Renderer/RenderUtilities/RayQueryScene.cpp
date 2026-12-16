#include "RayQueryScene.hpp"
#include "FullscreenEffectPipeline.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/allocator.hpp"
#include "../../Rhi/vkbuffer.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/synch.hpp"
#include "../../Rhi/vulkan_window.hpp"
#include "../../Scene/RenderBatch.hpp"
#include <algorithm>
#include <cmath>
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
};
struct MeshData {
    VkDeviceAddress positions, indices;
    std::uint64_t entity;
    std::uint32_t material, padding;
};
static_assert(sizeof(Parameters) == 96 && sizeof(MeshData) == 32);

struct InstanceKey {
    std::uint64_t generation, entity;
    std::uint32_t mesh, material;
    glm::mat4 transform;
    bool operator==(const InstanceKey&) const = default;
};

bool ValidTransform(const glm::mat4& m) {
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row)
            if (!std::isfinite(m[col][row])) return false;
    const float det = glm::determinant(glm::mat3(m));
    return std::isfinite(det) && det != 0.0f;
}

struct Acceleration {
    lut::Buffer storage;
    AccelerationHandle object;
    VkDeviceAddress address{};
    VkDeviceSize bytes{};
};

struct World {
    std::vector<InstanceKey> keys;
    std::unordered_map<std::uint64_t, std::shared_ptr<Acceleration>> bottom;
    Acceleration top;
    lut::Buffer meshes;
    std::uint64_t triangles{}, bytes{};
};

struct BuildJob {
    VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    VkAccelerationStructureBuildRangeInfoKHR range{};
    VkAccelerationStructureBuildGeometryInfoKHR Info() const {
        VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
        info.type = geometry.geometryType == VK_GEOMETRY_TYPE_INSTANCES_KHR
            ? VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR : VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        info.geometryCount = 1;
        info.pGeometries = &geometry;
        info.dstAccelerationStructure = destination;
        return info;
    }
    VkAccelerationStructureKHR destination{};
};

// Build inputs and scratch live only until the submitting frame's fence signals.
struct Build {
    lut::Buffer instances, scratch;
    VkDeviceSize maxScratch{};
    VkDeviceAddress scratchAddress{};
    std::vector<BuildJob> jobs;

    void Add(VkDevice device, const lut::Allocator& allocator, Acceleration& result, BuildJob job) {
        const auto info = job.Info();
        VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        vkGetAccelerationStructureBuildSizesKHR(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
            &info, &job.range.primitiveCount, &sizes);
        maxScratch = std::max(maxScratch, sizes.buildScratchSize);
        result.bytes = sizes.accelerationStructureSize;
        result.storage = lut::create_buffer(allocator, result.bytes, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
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
        jobs.push_back(job);
    }

    void Record(VkCommandBuffer cmd, FrameGraphCapture& graph) const {
        if (jobs.size() > 1) graph.Pass("Ray Query build BLAS", "Ray Query");
        for (const auto& job : jobs) {
            auto info = job.Info();
            if (info.type == VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR)
                graph.Pass("Ray Query build TLAS", "Ray Query");
            info.scratchData.deviceAddress = scratchAddress;
            const auto* range = &job.range;
            vkCmdBuildAccelerationStructuresKHR(cmd, 1, &info, &range);
            // One aligned scratch range is shared by every build. Publish the BLAS
            // for future TLAS builds as well as the final traversal on this queue.
            Barrier(cmd, kBuild, kRead | kWrite, kBuild | kCompute, kRead | kWrite);
        }
    }
};

struct Frame {
    std::shared_ptr<World> world;
    std::unique_ptr<Build> build;
    lut::Buffer pixels;
    VkExtent2D extent{};
    VkDescriptorSet set{};
};
} // namespace

struct RayQueryScene::Impl {
    VkPhysicalDeviceAccelerationStructurePropertiesKHR limits{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
    VkDeviceSize maxStorage{};
    VkFormat format{};
    lut::DescriptorSetLayout bindings;
    lut::PipelineLayout layout;
    lut::Pipeline trace, display;
    lut::DescriptorPool pool;
    std::vector<Frame> frames;
    std::shared_ptr<World> current;
    std::vector<InstanceKey> keys;
    std::size_t slot{};
    std::vector<const RenderBatch*> batches;
    Parameters params{};
    std::string failure;

    void Initialize(const lut::VulkanWindow&, std::size_t count);
    std::shared_ptr<World> CreateWorld(VkDevice, const lut::Allocator&, std::span<const RayQueryGeometry>, Build&);
    void Bind(VkDevice, const lut::Allocator&, Frame&, VkExtent2D);
};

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

    const auto code = lut::load_file_u32("Assets/Shaders/spirv/ray_query.comp.spv");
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
    trace = lut::Pipeline(device, pipeline);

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

std::shared_ptr<World> RayQueryScene::Impl::CreateWorld(VkDevice device, const lut::Allocator& allocator,
    std::span<const RayQueryGeometry> geometry, Build& build) {
    if (keys.size() > limits.maxInstanceCount || keys.size() > (1u << 24) ||
        keys.size() * sizeof(MeshData) > maxStorage)
        throw lut::Error("Ray Query instance limit exceeded");

    auto world = std::make_shared<World>();
    world->keys = keys;
    // Keep hidden meshes warm only while their original upload generation exists.
    if (current) {
        for (const auto& mesh : geometry) {
            if (const auto it = current->bottom.find(mesh.generation); it != current->bottom.end())
                world->bottom.emplace(it->first, it->second);
        }
    }
    std::vector<VkAccelerationStructureInstanceKHR> instances;
    std::vector<MeshData> meshes;
    instances.reserve(keys.size());
    meshes.reserve(keys.size());
    for (const auto& key : keys) {
        const auto& input = geometry[key.mesh];
        auto& bottom = world->bottom[key.generation];
        if (!bottom) {
            BuildJob job;
            job.geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
            job.geometry.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
            auto& triangles = job.geometry.geometry.triangles;
            triangles = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
            triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
            triangles.vertexData.deviceAddress = input.positions;
            triangles.vertexStride = 3 * sizeof(float);
            triangles.maxVertex = input.vertexCount - 1;
            triangles.indexType = VK_INDEX_TYPE_UINT32;
            triangles.indexData.deviceAddress = input.indices;
            job.range.primitiveCount = input.indexCount / 3;
            if (job.range.primitiveCount > limits.maxPrimitiveCount)
                throw lut::Error("Ray Query primitive limit exceeded");
            bottom = std::make_shared<Acceleration>();
            build.Add(device, allocator, *bottom, job);
        }
        VkAccelerationStructureInstanceKHR instance{};
        // Vulkan takes three row vectors. GLM indexes matrices by column.
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 4; ++col)
                instance.transform.matrix[row][col] = key.transform[col][row];
        instance.instanceCustomIndex = static_cast<std::uint32_t>(meshes.size());
        instance.mask = 0xff;
        instance.accelerationStructureReference = bottom->address;
        instances.push_back(instance);
        meshes.push_back({input.positions, input.indices, key.entity, key.material, 0});
        world->triangles += input.indexCount / 3;
    }
    constexpr auto hostWrite = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
    const auto meshBytes = meshes.size() * sizeof(MeshData);
    world->meshes = lut::create_buffer(allocator, meshBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, hostWrite);
    Check(vmaCopyMemoryToAllocation(allocator.allocator, meshes.data(), world->meshes.allocation,
        0, meshBytes), "mesh table upload");

    // Inline VkAccelerationStructureInstanceKHR arrays need a 16-byte device address.
    const auto instanceBytes = instances.size() * sizeof(VkAccelerationStructureInstanceKHR);
    build.instances = lut::create_buffer(allocator, instanceBytes + 15, VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, hostWrite);
    const auto base = Address(device, build.instances);
    const auto offset = (16 - base % 16) % 16;
    Check(vmaCopyMemoryToAllocation(allocator.allocator, instances.data(), build.instances.allocation,
        offset, instanceBytes), "instance upload");
    BuildJob top;
    top.geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    auto& data = top.geometry.geometry.instances;
    data = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
    data.data.deviceAddress = base + offset;
    top.range.primitiveCount = static_cast<std::uint32_t>(instances.size());
    build.Add(device, allocator, world->top, top);
    world->bytes = world->top.bytes;
    for (const auto& entry : world->bottom) world->bytes += entry.second->bytes;

    const VkDeviceSize alignment = limits.minAccelerationStructureScratchOffsetAlignment;
    build.scratch = lut::create_buffer(allocator, build.maxScratch + alignment,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
    build.scratchAddress = (Address(device, build.scratch) + alignment - 1) & ~(alignment - 1);
    return world;
}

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
    const VkDescriptorBufferInfo meshes{current->meshes.buffer, 0, VK_WHOLE_SIZE};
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
        mImpl->failure.clear();
    }
}

bool RayQueryScene::Prepare(const lut::VulkanWindow& window, const lut::Allocator& allocator,
    std::size_t slot, std::size_t frameCount, std::span<const RayQueryGeometry> geometry,
    std::span<const RenderBatch> candidates, VkExtent2D extent, RayQueryView mode,
    const glm::mat4& viewProjection, glm::vec3 eye, RayQueryStatistics& stats, bool forLighting) {
    const auto releaseSlot = [&] {
        if (!mImpl || slot >= mImpl->frames.size()) return;
        auto& frame = mImpl->frames[slot];
        frame.world.reset();
        frame.build.reset();
        frame.pixels = {};
        frame.extent = {};
    };
    stats.active = false;
    stats.blasCount = stats.instanceCount = stats.skippedCount = 0;
    stats.triangleCount = stats.bytes = 0;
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
        frame.build.reset();
        impl.keys.clear();
        impl.batches.clear();
        impl.keys.reserve(candidates.size());
        for (const auto& batch : candidates) {
            if (batch.isSkinned || batch.isPortalClone || batch.meshIndex >= geometry.size() ||
                !geometry[batch.meshIndex].generation || !ValidTransform(batch.transform)) {
                ++stats.skippedCount;
                continue;
            }
            impl.keys.push_back({geometry[batch.meshIndex].generation, batch.entityId,
                batch.meshIndex, batch.materialIndex, batch.transform});
            impl.batches.push_back(&batch);
        }
        if (impl.keys.empty()) {
            Invalidate();
            releaseSlot();
            stats.message = "No eligible rigid meshes.";
            return false;
        }
        if (!impl.current || impl.current->keys != impl.keys) {
            frame.build = std::make_unique<Build>();
            impl.current = impl.CreateWorld(window.device, allocator, geometry, *frame.build);
        }
        if (mode != RayQueryView::Off) {
            impl.Bind(window.device, allocator, frame, extent);
        } else {
            frame.world = impl.current;
            frame.pixels = {};
            frame.extent = {};
        }
        impl.params = {glm::inverse(viewProjection), glm::vec4(eye, 1.0f),
            {extent.width, extent.height, static_cast<std::uint32_t>(mode), 0}};
        stats.active = true;
        stats.blasCount = static_cast<std::uint32_t>(impl.current->bottom.size());
        stats.instanceCount = static_cast<std::uint32_t>(impl.keys.size());
        stats.triangleCount = impl.current->triangles;
        stats.bytes = impl.current->bytes;
        if (frame.build) {
            stats.blasBuilds += frame.build->jobs.size() - 1;
            ++stats.tlasBuilds;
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
    return {mImpl->current->top.object.handle, mImpl->current->meshes.buffer, mImpl->batches};
}

bool RayQueryScene::DebugView() const { return mImpl->params.info.z != 0; }

void RayQueryScene::RecordBuild(VkCommandBuffer cmd, FrameGraph* frameGraph) {
    const auto& build = mImpl->frames[mImpl->slot].build;
    FrameGraphCapture graph(frameGraph);
    if (build) build->Record(cmd, graph);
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
