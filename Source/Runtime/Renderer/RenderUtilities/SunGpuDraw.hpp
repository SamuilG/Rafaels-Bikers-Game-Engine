#pragma once

#include "GpuStaticDraw.hpp"

namespace engine {

// Only for the main directional cascades, before G-buffer culling. Borrow
// the immutable meshlet hierarchy and this fence slot's indirect buffers.
// Receiver masks and depth are independent of the camera's visibility.
class SunGpuDraw {
public:
    using Stats = GpuStaticDraw::Stats;
    // A cache hit preserves the counters from the last completed draw.
    const Stats& LastStats(uint32_t layer) const { return mStats[layer]; }

    // Prepare after GpuStaticDraw::Prepare succeeds, on the same fence slot.
    // Recreate this helper with the shadow array after draining the queue.
    bool Prepare(const labut2::VulkanContext& context, const labut2::Allocator& allocator,
                 GpuStaticDraw& gpu, uint32_t resolution, std::array<VkImageView, 3> views) {
        if (mUnavailable || !gpu.HasScene() || !resolution) return false;
        try {
            if (mFrames.empty()) {
                if (!mPyramid.ConfigureLayers(context, allocator, {resolution, resolution}, views)) return false;
                mViews = views;
                mResolution = resolution;
                mPool = GpuStaticDraw::CreatePool(context.device, uint32_t(gpu.mFrames.size() * views.size()));
                mFrames.resize(gpu.mFrames.size());
                for (auto& frame : mFrames)
                    for (auto& layer : frame.layers)
                        layer.set = labut2::alloc_desc_set(context, mPool.handle, gpu.mSetLayout.handle);
            }
            if (views != mViews || resolution != mResolution || gpu.mFrames.size() != mFrames.size()) return false;
            auto& frame = mFrames[gpu.mSlot];
            const bool changed = frame.scene.lock() != gpu.mScene;
            for (size_t i = 0; i < frame.layers.size(); ++i) {
                auto& layer = frame.layers[i];
                if (changed) {
                    layer.selection = GpuStaticDraw::Mapped(allocator, gpu.SelectionBytes(),
                        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT, layer.mask);
                    layer.readback = GpuStaticDraw::Mapped(allocator, sizeof(Stats),
                        VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT, layer.result);
                    gpu.BindSet(context.device, gpu.mFrames[gpu.mSlot], layer.set, layer.selection.buffer, mPyramid);
                    mStats[i] = {};
                } else if (layer.submitted) {
                    GpuStaticDraw::Check(vmaInvalidateAllocation(allocator.allocator, layer.readback.allocation, 0, sizeof(Stats)));
                    std::memcpy(&mStats[i], layer.result, sizeof(Stats));
                }
                layer.submitted = false;
            }
            frame.scene = gpu.mScene;
            mGpu = &gpu;
            return true;
        } catch (const std::exception& e) {
            std::fprintf(stderr, "Sun GPU culling disabled, using CPU draws: %s\n", e.what());
            mUnavailable = true;
            return false;
        }
    }

    // selected[original source slot] == 1 for admitted static casters.
    // Submit each layer at most once per frame, after ending the occluder
    // pass. The layer is DEPTH_ATTACHMENT_OPTIMAL on both entry and exit.
    void Cull(VkCommandBuffer cmd, uint32_t layer, const glm::mat4& lightVP,
              VkImage depth, std::span<const uint8_t> selected) {
        auto& gpu = *mGpu;
        const auto& scene = *gpu.mScene;
        auto& target = mFrames[gpu.mSlot].layers.at(layer);
        // A later pass may replay the camera's commands for motion vectors.
        // Never overwrite them once the main camera has made its cut.
        if (target.submitted || gpu.mFrames[gpu.mSlot].submitted || selected.size() != scene.sources.size())
            throw labut2::Error("Invalid sun culling pass");

        // Resolve against pages resident BEFORE the G-buffer upload. The
        // camera's Stream() orders eviction after all these index reads.
        // Missing pages descend to resident children or pinned leaves. Sun
        // draws never displace camera geometry or trigger additional IO.
        if (scene.pagePool)
            std::memcpy(target.mask, scene.pagePool->Table().data(), scene.FeedbackBytes());
        auto* mask = static_cast<uint8_t*>(target.mask) + scene.FeedbackBytes();
        for (size_t i = 0; i < selected.size(); ++i) mask[i] = !selected[i];

        // In the shared culling shader the orthographic W row is (0,0,0,1).
        // The error bound is therefore constant over the cascade's depth.
        // Light-space axes are rotated: a diagonal matrix element alone
        // would underestimate scale, sometimes by the full extent. Compare
        // unshifted task depths against the biased depth of the occluders:
        // valid constant/slope biases only move casters farther from the sun.
        const auto rows = glm::transpose(lightVP);
        const float scale = std::max(glm::length(glm::vec3(rows[0])), glm::length(glm::vec3(rows[1])));
        const auto count = gpu.LodEnabled() ? scene.taskCount : scene.leafCount;
        const GpuStaticDraw::Camera camera{lightVP, glm::vec2(float(mResolution)), 0.05f, count,
            0.5f * mResolution * scale, gpu.mPixelError, scene.leafCount, scene.Pages()};
        gpu.Dispatch(cmd, camera, depth, mViews[layer], VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, layer,
            mPyramid, target.set, target.selection.allocation, target.readback.buffer, sizeof(Stats));
        target.submitted = true;
        gpu.mFrames[gpu.mSlot].borrowed = true;
    }

    // After loading the occluder pass, bind the shadow pipeline and push
    // the same light VP. Position, UV and model matrix use bindings 0,1,2.
    template<class BindMaterial>
    void Draw(VkCommandBuffer cmd, const RigidGeometry& geometry, BindMaterial bindMaterial) const {
        mGpu->Draw<false, true>(cmd, geometry, bindMaterial);
    }

private:
    struct Layer {
        VkDescriptorSet set{};
        labut2::Buffer selection, readback;
        void* mask = nullptr;
        void* result = nullptr;
        bool submitted = false;
    };
    struct Frame {
        std::weak_ptr<GpuStaticScene> scene;
        std::array<Layer, 3> layers;
    };
    GpuStaticDraw* mGpu = nullptr;
    uint32_t mResolution = 0;
    bool mUnavailable = false;
    std::array<VkImageView, 3> mViews{};
    std::array<Stats, 3> mStats{};
    OcclusionPyramid mPyramid;
    labut2::DescriptorPool mPool;
    std::vector<Frame> mFrames;
};

} // namespace engine
