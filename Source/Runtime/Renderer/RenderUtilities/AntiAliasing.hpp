#pragma once
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include "../../Rhi/vkimage.hpp"
#include "../../Rhi/vkbuffer.hpp"
#include "../../Rhi/vkobject.hpp"
#include "../../Scene/RenderBatch.hpp"
#include "../../Scene/model_loader/engine_model.hpp"
#include "../../UserState/RenderSettings.hpp"
#include "RenderParameters.hpp"
#include "RenderWorker.hpp"
#include <glm/glm.hpp>
#include <array>
#include <functional>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine {
class FrameGraph;

struct MsaaSupport {
    uint32_t sampleCounts = 1;
    VkResolveModeFlagBits depthResolve = VK_RESOLVE_MODE_NONE;
};
MsaaSupport QueryMsaaSupport(VkPhysicalDevice device);
uint32_t SelectMsaaSamples(uint32_t requested, uint32_t supported);
glm::vec2 TemporalJitter(uint32_t frame); // Halton (2,3), in pixel units.

// Shared scratch attachments: all portal and main passes execute sequentially
// on the graphics queue and resolve to their own single-sample destinations.
struct MsaaTargets {
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    VkResolveModeFlagBits depthResolve = VK_RESOLVE_MODE_NONE;
    std::array<labut2::ImageWithView, 3> colors;
    labut2::ImageWithView depth;
    void Configure(const labut2::VulkanContext&, const labut2::Allocator&, VkExtent2D,
        uint32_t count, VkResolveModeFlagBits);
    void Attach(VkCommandBuffer, VkRenderingAttachmentInfo* colors,
        VkRenderingAttachmentInfo& depth) const;
    void AttachDepth(VkCommandBuffer, VkRenderingAttachmentInfo& depth) const;
};

struct TemporalGeometry {
    const std::vector<labut2::Buffer>& positions;
    const std::vector<labut2::Buffer>& indices;
    std::span<const EngineMesh> meshes;
    const std::unordered_map<uint32_t, labut2::Buffer>& joints;
    const std::unordered_map<uint32_t, labut2::Buffer>& weights;
    // Only set when multiDrawIndirect and drawIndirectFirstInstance are enabled.
    const labut2::Allocator* allocator = nullptr;
    uint32_t maxDrawIndirectCount = 0;
    // Replay the main view's culled commands with positions at binding 0
    // and the original per-instance model matrices at binding 1. QueueMotion
    // can invoke this concurrently with main-view culling and draw recording.
    std::function<void(VkCommandBuffer)> drawStatic;
};

// A separate visibility-tested motion pass keeps the existing material/shadow
// descriptor and 128-byte push-constant ABI intact. All CPU-written buffers are
// per frame slot and reused only after that slot's existing fence completes.
class TemporalAntiAliasing {
public:
    void Initialize(const labut2::VulkanContext&, const char* shaderDirectory = "Assets/Shaders/spirv");
    void Resize(const labut2::VulkanContext&, const labut2::Allocator&, VkExtent2D, size_t frameSlots);
    void ResetHistory();
    void Shutdown(); // Caller has completed outstanding graphics submissions.
    bool BeginFrame(const RenderSettings&, const glm::mat4& view, const glm::mat4& projection,
        glm::vec2 viewportSize, const void* scene, bool enabled, bool jitterEnabled = true, uint32_t jitterPhases = 16,
        VkExtent2D activeExtent = {});
    void Prepare(const labut2::VulkanContext&, const labut2::Allocator&, size_t slot,
        const glm::mat4& jitteredViewProjection, const glm::mat4& jitteredProjection,
        const std::vector<RenderBatch>& opaque, const std::vector<RenderBatch>& skinned,
        const std::vector<glm::mat4>& bones, VkImageView currentColor, VkImageView depth,
        const glsl::CheckpointWaveParameters& checkpointWave = {}, VkImageView reactive = VK_NULL_HANDLE,
        std::span<const EngineMaterial> materials = {}, bool portal = false, glm::vec2 checkpointTiming = {});
    // Call once after Prepare on a retired frame slot. The ticket borrows
    // geometry until RecordMotion, Resolve or scope exit.
    struct MotionRecording {
        VkCommandBuffer commands{};
        RenderWorker::Ticket ticket;
    };
    [[nodiscard]] MotionRecording QueueMotion(size_t slot, const TemporalGeometry&, uint32_t staticCalls = 0);
    // Input color is COLOR_ATTACHMENT_OPTIMAL and supports transfer destination.
    // Depth is DEPTH_STENCIL_READ_ONLY_OPTIMAL. Restores the input color layout.
    // History is saved before particles, debug overlays and camera effects.
    void RecordMotion(VkCommandBuffer, size_t slot, const TemporalGeometry&, VkImage depth,
        FrameGraph*, const char* viewName = "", MotionRecording* recording = nullptr);
    void Resolve(VkCommandBuffer, size_t slot, VkImage color, const TemporalGeometry&,
        VkImage depth = VK_NULL_HANDLE, FrameGraph* graph = nullptr,
        VkImage reactive = VK_NULL_HANDLE, bool preserveCoverage = false, const char* viewName = "",
        bool motionAlreadyRecorded = false, MotionRecording* recording = nullptr);
    const labut2::ImageWithView& Motion() const { return mMotion; }
    bool SupportsStatic() const { return mStaticMotionPipe.handle != VK_NULL_HANDLE; }
    std::array<glm::mat4, 2> MotionReprojection() const;
    void Submitted();
    glm::vec2 Jitter() const { return mJitter; }
    bool HistoryValid() const { return mHistoryValid; }
    uint32_t FrameNumber() const { return mFrameNumber; }

private:
    struct alignas(16) Uniform {
        glm::mat4 currentViewProjection, previousViewProjection, inverseProjection;
        glm::vec4 parameters; // history weight, valid history, width, height
        glm::mat4 inverseViewProjection;
        glm::vec4 currentCameraPosition, previousCameraPosition;
        glsl::CheckpointWaveParameters checkpointWave;
        glm::vec4 options; // Reactive mask bound, checkpoint age and pose radius, reserved.
    };
    struct alignas(16) Object {
        glm::mat4 currentModel, previousModel;
        glm::uvec4 bones; // current base, previous base, vertex displacement, valid previous geometry
    };
    // A dense table per submitted/pending view. Chains index the upload array
    // directly, so a visible object never needs a separate map allocation.
    struct ObjectHistory {
        struct Entry { uint64_t entity; uint32_t mesh, next; bool clone; };
        std::vector<uint32_t> heads;
        std::vector<Entry> entries;
        std::vector<Object> objects;
        void Begin(size_t count);
        size_t Bucket(const RenderBatch&) const;
        const Object* Find(const RenderBatch&) const;
        void Append(const RenderBatch&, const Object&);
    };
    struct Draw { uint32_t mesh, object; bool skinned; };
    struct Frame {
        labut2::Buffer uniform, objects, bones, indirect;
        labut2::CommandPool motionPool;
        VkCommandBuffer motionCommands{};
        size_t objectCapacity = 0, boneCapacity = 0, indirectCapacity = 0;
        VkDescriptorSet motionSet{}, resolveSets[2]{};
        VkImageView colorView{};
        std::vector<Draw> draws;
        size_t rigidCount = 0;
        bool portal = false;
    };
    struct Run { VkBuffer positions, indices; uint32_t first, count; };
    std::vector<Run> mRuns;
    std::vector<VkDrawIndexedIndirectCommand> mCommands;
    bool PrepareIndirect(Frame&, const TemporalGeometry&);
    void DrawMotion(VkCommandBuffer, Frame&, const TemporalGeometry&);
    void RecordSecondary(Frame&, const TemporalGeometry&);
    labut2::DescriptorSetLayout mMotionSetLayout, mResolveSetLayout;
    labut2::PipelineLayout mMotionLayout, mResolveLayout;
    labut2::Pipeline mMotionPipe, mSkinnedMotionPipe, mStaticMotionPipe, mResolvePipe, mCopyPipe;
    labut2::DescriptorPool mPool;
    labut2::Sampler mSampler, mDepthSampler;
    std::array<labut2::ImageWithView, 2> mHistory;
    labut2::ImageWithView mMotion;
    std::vector<Frame> mFrames;
    std::array<bool, 2> mHistoryInitialized{};
    VkExtent2D mExtent{};
    VkExtent2D mActiveExtent{};
    VkExtent2D ActiveExtent() const { return mActiveExtent.width && mActiveExtent.height ? mActiveExtent : mExtent; }
    ObjectHistory mPreviousObjects, mPendingObjects;
    std::vector<glm::mat4> mPreviousBones, mPendingBones, mPackedBones;
    glm::mat4 mPreviousViewProjection{1}, mPendingViewProjection{1};
    glm::vec4 mPreviousCameraPosition{};
    glm::mat4 mLastView{1}, mLastProjection{1};
    glm::vec2 mLastViewport{}, mJitter{};
    RenderSettings mLastSettings;
    const void* mLastScene = nullptr;
    uint32_t mFrameNumber = 0, mReadHistory = 0;
    bool mHistoryValid = false, mEnabled = false, mHaveCamera = false;
    VkDevice mDevice{};
    uint32_t mGraphicsFamily = 0;
    bool mRecorderUnavailable = false;
    std::unique_ptr<RenderWorker> mRecorder;
};
struct AntiAliasingFrame {
    const MsaaTargets* msaa = nullptr;
    TemporalAntiAliasing* temporal = nullptr;
    size_t slot = 0;
    const TemporalGeometry* geometry = nullptr;
    std::array<TemporalAntiAliasing*, 2> portals{};
};
} // namespace engine
