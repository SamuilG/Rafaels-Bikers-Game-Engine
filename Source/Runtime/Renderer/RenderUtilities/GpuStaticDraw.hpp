#pragma once

#include "GpuStaticScene.hpp"
#include "OcclusionPyramid.hpp"
#include "../../UserState/RenderSettings.hpp"
#include <memory>
#include <cstdio>

namespace engine {

// The main camera cut feeds G-buffer and motion. Earlier sun cascades may
// borrow this slot's indirect scratch, with their own masks and depth.
// No CPU wait for visibility: counters are sampled after the slot fence.
class GpuStaticDraw {
    friend class SunGpuDraw;
    struct Camera {
        glm::mat4 viewProjection;
        glm::vec2 extent;
        float padding;
        uint32_t count;
        float focalPixels, pixelError;
        uint32_t leafCount, pages;
    };
    struct Stats {
        uint32_t outside, occluded, draws, triangles;
        uint32_t lodDraws, lodTriangles, lodRejected, pageMisses;
    };
    static_assert(sizeof(Camera) == 96 && sizeof(Stats) == 32);
    struct Frame {
        std::shared_ptr<GpuStaticScene> scene;
        labut2::Buffer selection, commands, counters, readback, staging;
        VkDescriptorSet set{};
        VkImageView pyramid{};
        void* mask = nullptr;
        void* result = nullptr;
        void* upload = nullptr;
        bool submitted = false, hasFeedback = false, borrowed = false;
    };
    using Command = VkDrawIndexedIndirectCommand;
    labut2::DescriptorSetLayout mSetLayout;
    labut2::PipelineLayout mLayout;
    labut2::Pipeline mPipeline;
    labut2::DescriptorPool mPool;
    OcclusionPyramid mPyramid;
    std::vector<Frame> mFrames;
    std::shared_ptr<GpuStaticScene> mScene;
    std::span<const RenderBatch> mCandidates;
    std::vector<uint8_t> mCameraResident;
    uint64_t mRevision = 0;
    uint32_t mMaxStorage = 0, mBudgetMiB = 0;
    VmaAllocator mAllocator = VK_NULL_HANDLE;
    bool mUnavailable = false;
    size_t mSlot = 0;
    VkExtent2D mExtent{};
    float mPadding = 0, mPixelError = 0;

    static void Check(VkResult result) {
        if (result != VK_SUCCESS) throw labut2::Error("Static culling Vulkan error {}", int(result));
    }

    bool Initialize(const labut2::VulkanContext& context, uint32_t slots) {
        VkPhysicalDeviceVulkan12Features vk12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &vk12;
        vkGetPhysicalDeviceFeatures2(context.physicalDevice, &features);
        if (!vk12.drawIndirectCount || !vkCmdDrawIndexedIndirectCount) return false;
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(context.physicalDevice, &props);
        mMaxStorage = props.limits.maxStorageBufferRange;
        const auto device = context.device;
        VkDescriptorSetLayoutBinding bindings[5]{};
        for (uint32_t i = 0; i < 5; ++i)
            bindings[i] = {i, i < 4 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setInfo.bindingCount = 5;
        setInfo.pBindings = bindings;
        VkDescriptorSetLayout set{};
        Check(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &set));
        mSetLayout = labut2::DescriptorSetLayout(device, set);
        VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Camera)};
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pSetLayouts = &set;
        layoutInfo.pPushConstantRanges = &push;
        VkPipelineLayout layout{};
        Check(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &layout));
        mLayout = labut2::PipelineLayout(device, layout);
        const auto code = labut2::load_file_u32("Assets/Shaders/spirv/static_stream_cull.comp.spv");
        VkShaderModuleCreateInfo shaderInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        shaderInfo.codeSize = code.size() * sizeof(uint32_t);
        shaderInfo.pCode = code.data();
        VkShaderModule shader{};
        Check(vkCreateShaderModule(device, &shaderInfo, nullptr, &shader));
        labut2::UniqueHandle<VkShaderModule, VkDevice, vkDestroyShaderModule> module(device, shader);
        VkComputePipelineCreateInfo create{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        create.layout = layout;
        create.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
            VK_SHADER_STAGE_COMPUTE_BIT, shader, "main"};
        VkPipeline pipeline{};
        Check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &create, nullptr, &pipeline));
        mPipeline = labut2::Pipeline(device, pipeline);
        mPool = CreatePool(device, slots);
        mFrames.resize(slots);
        for (auto& f : mFrames) f.set = labut2::alloc_desc_set(context, mPool.handle, set);
        return true;
    }

    static labut2::DescriptorPool CreatePool(VkDevice device, uint32_t slots) {
        VkDescriptorPoolSize sizes[]{{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4 * slots},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, slots}};
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets = slots;
        poolInfo.poolSizeCount = 2;
        poolInfo.pPoolSizes = sizes;
        VkDescriptorPool pool{};
        Check(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool));
        return labut2::DescriptorPool(device, pool);
    }

    static labut2::Buffer Mapped(const labut2::Allocator& allocator, VkDeviceSize size, VkBufferUsageFlags usage,
                                  VmaAllocationCreateFlags access, void*& data) {
        auto buffer = labut2::create_buffer(allocator, size, usage, access | VMA_ALLOCATION_CREATE_MAPPED_BIT);
        VmaAllocationInfo info{};
        vmaGetAllocationInfo(allocator.allocator, buffer.allocation, &info);
        data = info.pMappedData;
        if (!data) throw labut2::Error("Cannot map GPU culling buffer");
        return buffer;
    }

    VkDeviceSize SelectionBytes() const {
        return mScene->FeedbackBytes() + ((mScene->sources.size() + 3) & ~size_t(3));
    }

    void Bind(const labut2::Allocator& allocator, VkDevice device, Frame& f) {
        if (f.scene != mScene) {
            const auto feedback = mScene->FeedbackBytes();
            f.selection = Mapped(allocator, SelectionBytes(), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT, f.mask);
            f.readback = Mapped(allocator, sizeof(Stats) + feedback, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT, f.result);
            f.staging = {};
            f.upload = nullptr;
            if (mScene->pagePool)
                f.staging = Mapped(allocator, mScene->pagePool->MaxUploads() * ClusterPagePool::PageBytes,
                    VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT, f.upload);
            constexpr auto indirect = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
            f.commands = labut2::create_buffer(allocator, mScene->taskCount * sizeof(Command), indirect, 0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
            f.counters = labut2::create_buffer(allocator, sizeof(Stats) + feedback + mScene->runs.size() * sizeof(uint32_t),
                indirect | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
            f.scene = mScene;
        }
        f.pyramid = mPyramid.View();
        BindSet(device, f, f.set, f.selection.buffer, mPyramid);
    }

    void BindSet(VkDevice device, const Frame& f, VkDescriptorSet set, VkBuffer selection,
                 const OcclusionPyramid& pyramid) const {
        VkDescriptorBufferInfo buffers[]{{mScene->tasks.buffer, 0, VK_WHOLE_SIZE}, {selection, 0, VK_WHOLE_SIZE},
            {f.commands.buffer, 0, VK_WHOLE_SIZE}, {f.counters.buffer, 0, VK_WHOLE_SIZE}};
        VkDescriptorImageInfo image{pyramid.Sampler(), pyramid.View(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet writes[5]{};
        for (uint32_t i = 0; i < 4; ++i)
            writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, i, 0, 1,
                VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &buffers[i]};
        writes[4] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 4, 0, 1,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &image};
        vkUpdateDescriptorSets(device, 5, writes, 0, nullptr);
    }

    void Stream(VkCommandBuffer cmd, Frame& f) {
        auto& pool = *mScene->pagePool;
        const auto* scores = reinterpret_cast<const uint32_t*>(static_cast<const std::byte*>(f.result) + sizeof(Stats));
        ClusterPagePool::Upload uploads[ClusterPagePool::UploadLimit];
        const auto count = pool.Update(*mScene->pageSource,
            std::span(scores, f.hasFeedback && LodEnabled() ? mScene->Pages() : 0u), f.upload, uploads);
        std::memcpy(f.mask, pool.Table().data(), pool.Table().size_bytes());
        if (!count) return;
        constexpr VkDeviceSize bytes = ClusterPagePool::PageBytes;
        Check(vmaFlushAllocation(mAllocator, f.staging.allocation, 0, count * bytes));
        VkBufferCopy regions[ClusterPagePool::UploadLimit];
        for (uint32_t i = 0; i < count; ++i)
            regions[i] = {i * bytes, uploads[i].firstIndex * sizeof(uint32_t), bytes};

        // The pool is shared by all frame slots on the graphics queue.
        // Finish earlier shadow, G-buffer and motion index fetches before reuse.
        // This frame's table can only be consumed after recording the copy.
        const auto target = mScene->partitionIndices.buffer;
        constexpr auto read = VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT;
        constexpr auto copy = VK_PIPELINE_STAGE_2_COPY_BIT;
        labut2::buffer_barrier(cmd, target, read | copy, VK_ACCESS_2_INDEX_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
            copy, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        vkCmdCopyBuffer(cmd, f.staging.buffer, target, count, regions);
        labut2::buffer_barrier(cmd, target, copy, VK_ACCESS_2_TRANSFER_WRITE_BIT, read, VK_ACCESS_2_INDEX_READ_BIT);
    }

public:
    void Invalidate() { mRevision = 0; mScene.reset(); mCandidates = {}; }
    void ReleaseMeshes(uint32_t first, size_t count) {
        if (!mScene || !count) return;
        for (const auto& source : mScene->sources) {
            if (source.entity && source.mesh >= first && source.mesh - first < count) {
                Invalidate();
                break;
            }
        }
    }
    // Scene targets are recreated after the graphics queue has drained.
    // Invalidate descriptors even if the driver recycles identical handles.
    void ResetDepth() {
        for (auto& frame : mFrames) frame.pyramid = VK_NULL_HANDLE;
        mPyramid = {};
    }
    void Retire(size_t slot) {
        if (slot < mFrames.size() && mFrames[slot].scene != mScene) {
            auto& f = mFrames[slot];
            const auto set = f.set;
            f = {};
            f.set = set;
        }
    }
    bool Layered() const { return mScene->layered; }
    uint32_t Calls() const { return mPixelError > 0.f ? uint32_t(mScene->runs.size()) : mScene->leafRuns; }
    std::span<const uint8_t> Resident() const {
        return mCameraResident.empty() ? mScene->resident : mCameraResident;
    }
    bool HasScene() const { return bool(mScene); }
    uint32_t StreamBudget() const { return mBudgetMiB; }
    bool LodEnabled() const { return mPixelError > 0.f; }
    size_t ShadowSlotCount() const { return mScene ? mScene->sources.size() : 0; }
    uint32_t ShadowSlot(const RenderBatch& b) const {
        if (!mScene || !b.isStatic || !b.castShadow || b.isSkinned || b.isPortalClone ||
            b.mainViewOnly || b.clipPlane != glm::vec4(0)) return UINT32_MAX;
        // Build/Remap already validated the complete ID, mesh, material and
        // transform. Only the exact borrowed snapshot row can reuse that
        // result. HLOD proxies can share entity IDs but never that address.
        const auto slot = mScene->Lookup(uint32_t(b.entityId));
        if (slot == UINT32_MAX) return slot;
        const auto live = mScene->live.empty() ? slot : mScene->live[slot];
        return live < mCandidates.size() && &mCandidates[live] == &b ? slot : UINT32_MAX;
    }

    bool Prepare(const labut2::VulkanContext& context, const labut2::Allocator& allocator, VkCommandPool pool,
        size_t slot, size_t slots, VkExtent2D extent, VkImageView depth, const RigidGeometry& geometry,
        std::span<const EngineMaterial> materials, std::span<const RenderBatch> candidates,
        std::span<const uint8_t> staticSlots, std::span<const uint8_t> fading, std::span<const uint8_t> replaced,
        uint64_t revision, float padding, uint32_t limit, RenderStatistics& stats, float pixelError, uint32_t budgetMiB,
        bool preserveEmitters = false) {
        if (candidates.size() < 2048) {
            Invalidate();
            return false;
        }
        if (mUnavailable || candidates.size() > UINT32_MAX || !limit ||
            staticSlots.size() != candidates.size() || fading.size() != candidates.size() ||
            (!replaced.empty() && replaced.size() != candidates.size())) return false;
        try {
            if ((!mPipeline.handle && !Initialize(context, uint32_t(slots))) ||
                !mPyramid.Configure(context, allocator, extent, depth)) {
                mUnavailable = true;
                return false;
            }
            if (mFrames.size() != slots || slot >= slots) return false;
            if (mBudgetMiB != budgetMiB) {
                Invalidate();
                mBudgetMiB = budgetMiB;
            }
            if (revision != mRevision && mScene) {
                mScene->Remap(candidates, staticSlots);
                mRevision = revision;
            }
            if (revision != mRevision) {
                auto scene = std::make_shared<GpuStaticScene>();
                if (!scene->Build(context, allocator, pool, geometry, materials, candidates, staticSlots, limit, mMaxStorage, budgetMiB))
                    scene.reset();
                mScene = std::move(scene);
                mRevision = revision;
            }
            if (!mScene) return false;
            mCandidates = candidates;
            // Only non-resident dynamic slots can disappear at the same
            // revision. GPU source indices and in-flight masks remain stable.
            if (mScene->resident.size() > candidates.size()) mScene->resident.resize(candidates.size());
            mExtent = extent;
            mPadding = std::max(0.f, padding);
            mPixelError = pixelError > 0.f && std::isfinite(pixelError) ? std::clamp(pixelError, 0.25f, 4.f) : 0.f;
            mSlot = slot;
            auto& f = mFrames[slot];
            mAllocator = allocator.allocator;
            if (mScene->pagePool) {
                stats.clusterStream = mScene->pagePool->Stats();
                stats.clusterStream.diskBacked = mScene->pageSource->OnDisk();
            }
            stats.clusterStream.indexBytes = mScene->indexBytes;
            f.hasFeedback = f.submitted && f.scene == mScene;
            if (f.hasFeedback) {
                Check(vmaInvalidateAllocation(mAllocator, f.readback.allocation, 0, sizeof(Stats) + mScene->FeedbackBytes()));
                Stats result{};
                std::memcpy(&result, f.result, sizeof(Stats));
                stats.gpuCulled = result.outside;
                stats.gpuOccluded = result.occluded;
                stats.gpuDraws = result.draws;
                stats.gpuTriangles = result.triangles;
                stats.gpuLodDraws = result.lodDraws;
                stats.gpuLodTriangles = result.lodTriangles;
                stats.clusterStream.pageMisses = result.pageMisses;
            }
            f.submitted = f.borrowed = false;
            if (f.scene != mScene || f.pyramid != mPyramid.View()) Bind(allocator, context.device, f);
            // The HLOD selection is indexed by source slot. Never re-sort,
            // re-upload transforms or rebuild meshlets on an HLOD boundary.
            auto* mask = static_cast<uint8_t*>(f.mask) + mScene->FeedbackBytes();
            if (!mScene->live.empty()) {
                for (size_t i = 0; i < mScene->live.size(); ++i) {
                    const auto slot = mScene->live[i];
                    mask[i] = slot == UINT32_MAX || fading[slot] || (!replaced.empty() && replaced[slot]);
                }
            } else if (replaced.empty()) std::memcpy(mask, fading.data(), fading.size());
            else for (size_t i = 0; i < fading.size(); ++i) mask[i] = fading[i] | replaced[i];
            // This mask only affects camera draws. The light index is being built in
            // parallel, so route potential emitters through the regular instance stream
            // where individual membership is available when recording the G-buffer.
            mCameraResident.clear();
            if (preserveEmitters && !mScene->emitterSlots.empty()) {
                mCameraResident = mScene->resident;
                for (const auto source : mScene->emitterSlots) {
                    const auto slot = mScene->live.empty() ? source : mScene->live[source];
                    if (slot >= mCameraResident.size()) continue;
                    mask[source] = 1;
                    mCameraResident[slot] = 0;
                }
            }
            stats.gpuTasks = mScene->leafCount;
            stats.gpuLodGroups = mScene->taskCount - mScene->leafCount;
            return true;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "Static culling disabled, using CPU draws: %s\n", e.what());
            mUnavailable = true;
            return false;
        }
    }

    // Called between two dynamic-rendering instances. Only this frame's
    // already shaded occluders are sampled. No temporal reprojection or
    // speculative culling across camera cuts.
    void Cull(VkCommandBuffer cmd, const glm::mat4& viewProjection, float projectionY, VkImage depth, VkImageView view) {
        auto& f = mFrames[mSlot];
        if (mScene->pagePool) Stream(cmd, f);
        // Use the unjittered focal length for LOD and the actual jittered
        // matrix for the visibility test. The two passes share one cut.
        const auto count = mPixelError > 0.f ? mScene->taskCount : mScene->leafCount;
        Camera camera{viewProjection, {float(mExtent.width), float(mExtent.height)}, mPadding, count,
            0.5f * float(mExtent.height) * std::abs(projectionY), mPixelError, mScene->leafCount, mScene->Pages()};
        Dispatch(cmd, camera, depth, view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, 0,
            mPyramid, f.set, f.selection.allocation, f.readback.buffer, sizeof(Stats) + mScene->FeedbackBytes());
        f.submitted = true;
    }

private:
    void Dispatch(VkCommandBuffer cmd, const Camera& camera, VkImage depth, VkImageView view,
                  VkImageLayout attached, uint32_t layer, OcclusionPyramid& pyramid, VkDescriptorSet set,
                  VmaAllocation selection, VkBuffer readback, VkDeviceSize resultBytes) {
        auto& f = mFrames[mSlot];
        constexpr auto compute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        constexpr auto tests = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        constexpr auto write = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        constexpr auto sampled = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, layer, 1};
        Check(vmaFlushAllocation(mAllocator, selection, 0, VK_WHOLE_SIZE));
        if (f.borrowed) {
            // Finish the preceding sun draw and statistics copy before
            // either indirect buffer is reused for another cut in this slot.
            constexpr auto indirect = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
            constexpr auto transfer = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
            constexpr auto reads = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
            constexpr auto writes = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
            labut2::buffer_barrier(cmd, f.commands.buffer, indirect | compute, reads | writes, compute, writes);
            labut2::buffer_barrier(cmd, f.counters.buffer, indirect | compute | transfer,
                reads | writes | VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                transfer, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        }
        vkCmdFillBuffer(cmd, f.counters.buffer, 0, VK_WHOLE_SIZE, 0);
        labut2::image_barrier(cmd, depth, tests, write, attached, compute, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, sampled, range);
        pyramid.Record(cmd, view);
        labut2::buffer_barrier(cmd, f.counters.buffer, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            compute, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeline.handle);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mLayout.handle, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cmd, mLayout.handle, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(camera), &camera);
        vkCmdDispatch(cmd, (camera.count + 63) / 64, 1, 1);
        labut2::buffer_barrier(cmd, f.commands.buffer, compute, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
        labut2::buffer_barrier(cmd, f.counters.buffer, compute | VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
            VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COPY_BIT,
            VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
        const VkBufferCopy copy{0, 0, resultBytes};
        vkCmdCopyBuffer(cmd, f.counters.buffer, readback, 1, &copy);
        labut2::buffer_barrier(cmd, readback, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
        labut2::image_barrier(cmd, depth, compute, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, sampled,
            tests, write | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT, attached, range);
    }

public:
    template<bool Motion, bool Shadow = false, class BindMaterial>
    void Draw(VkCommandBuffer cmd, const RigidGeometry& geometry, BindMaterial bindMaterial) const {
        const auto& f = mFrames[mSlot];
        const auto instances = mScene->transforms.buffer;
        const VkDeviceSize zeros[4]{};
        uint32_t material = UINT32_MAX;
        for (size_t i = 0; i < Calls(); ++i) {
            const auto& run = mScene->runs[i];
            const auto mesh = run.mesh;
            if constexpr (!Motion) {
                if (material != run.material) bindMaterial(material = run.material);
            }
            const VkBuffer buffers[]{geometry.positions[mesh].buffer, Motion ? instances : geometry.texCoords[mesh].buffer,
                Shadow ? instances : geometry.normals[mesh].buffer, instances};
            vkCmdBindVertexBuffers(cmd, 0, Motion ? 2 : Shadow ? 3 : 4, buffers, zeros);
            vkCmdBindIndexBuffer(cmd, run.partitioned ? mScene->partitionIndices.buffer : geometry.indices[mesh].buffer,
                0, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexedIndirectCount(cmd, f.commands.buffer, run.first * sizeof(Command), f.counters.buffer,
                sizeof(Stats) + mScene->FeedbackBytes() + i * sizeof(uint32_t), run.count, sizeof(Command));
        }
    }
};

} // namespace engine
