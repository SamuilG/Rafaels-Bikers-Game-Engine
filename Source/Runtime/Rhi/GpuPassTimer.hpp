#pragma once
#include "GpuFrameTimer.hpp"

namespace labut2 {
// Consecutive completion timestamps partition the recorded graphics command
// stream. Results include synchronization between sections, not isolated shader
// costs. The caller consumes only after its normal frame-slot fence completes.
class GpuPassTimer {
public:
    struct Sample { uint32_t pass; double milliseconds; };
    struct Result {
        uint64_t frame = 0;
        std::optional<double> totalMs;
        std::vector<Sample> passes;
        bool overflow = false;
    };
    GpuPassTimer() = default;
    ~GpuPassTimer() { Shutdown(); }
    GpuPassTimer(const GpuPassTimer&) = delete;
    GpuPassTimer& operator=(const GpuPassTimer&) = delete;
    bool Initialize(const VulkanContext& context, size_t slots, uint32_t capacity = 512) {
        Shutdown();
        if (!slots || !capacity || capacity > 65536 || slots > UINT32_MAX / (capacity + 2)) return false;
        uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(context.physicalDevice, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(context.physicalDevice, &count, families.data());
        if (context.graphicsFamilyIndex >= count) return false;
        mValidBits = families[context.graphicsFamilyIndex].timestampValidBits;
        VkPhysicalDeviceProperties properties{}; vkGetPhysicalDeviceProperties(context.physicalDevice, &properties);
        mPeriod = properties.limits.timestampPeriod;
        if (!GpuTimestampMilliseconds(0, 1, mValidBits, mPeriod)) return false;
        VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        info.queryType = VK_QUERY_TYPE_TIMESTAMP; info.queryCount = uint32_t(slots * (capacity + 2));
        if (vkCreateQueryPool(context.device, &info, nullptr, &mPool) != VK_SUCCESS) { mPool = VK_NULL_HANDLE; return false; }
        mDevice = context.device; mCapacity = capacity; mSlots.resize(slots); return true;
    }
    void Shutdown() {
        if (mPool) vkDestroyQueryPool(mDevice, mPool, nullptr);
        mPool = VK_NULL_HANDLE; mDevice = VK_NULL_HANDLE; mSlots.clear(); mActive = nullptr;
    }
    bool Supported() const { return mPool != VK_NULL_HANDLE; }
    void DiscardPending() { for (auto& slot : mSlots) slot.pending = false; }
    bool Begin(VkCommandBuffer command, uint32_t slot, uint64_t frame) {
        if (!Supported() || slot >= mSlots.size()) return false;
        auto& state = mSlots[slot]; state.frame = frame; state.query = state.written = 0;
        state.open = state.pending = state.overflow = false; state.samples.clear();
        state.samples.reserve(mCapacity); mActive = &state; mCommand = command; mBase = slot * (mCapacity + 2);
        vkCmdResetQueryPool(command, mPool, mBase, mCapacity + 2);
        vkCmdWriteTimestamp(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, mPool, mBase);
        return true;
    }
    void Pass(uint32_t id, bool measured = true) {
        if (!mActive) return;
        Close();
        if (!measured) return;
        if (mActive->samples.size() == mCapacity) { mActive->overflow = true; return; }
        mActive->samples.push_back({id, mActive->query, 0}); mActive->open = true;
    }
    void End() {
        if (!mActive) return;
        Close(); WriteBoundary(); // Includes any unprofiled tail, including overflow.
        mActive->written = mActive->query + 1; mActive = nullptr;
    }
    void Submitted(uint32_t slot) {
        if (Supported() && slot < mSlots.size() && mSlots[slot].written) mSlots[slot].pending = true;
    }
    std::optional<Result> ConsumeCompleted(uint32_t slot) {
        if (!Supported() || slot >= mSlots.size() || !mSlots[slot].pending) return {};
        auto& state = mSlots[slot]; state.pending = false;
        Result output; output.frame = state.frame; output.overflow = state.overflow;
        struct Query { uint64_t value, available; };
        std::vector<Query> values(state.written);
        const auto status = vkGetQueryPoolResults(mDevice, mPool, slot * (mCapacity + 2), state.written,
            values.size() * sizeof(Query), values.data(), sizeof(Query), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
        if (status != VK_SUCCESS || std::any_of(values.begin(), values.end(), [](const auto& value) { return !value.available; })) return output;
        output.totalMs = GpuTimestampMilliseconds(values.front().value, values.back().value, mValidBits, mPeriod);
        if (!output.totalMs) return output;
        for (const auto& sample : state.samples)
            if (auto duration = GpuTimestampMilliseconds(values[sample.begin].value, values[sample.end].value, mValidBits, mPeriod))
                output.passes.push_back({sample.pass, *duration});
        return output;
    }
private:
    struct Interval { uint32_t pass, begin, end; };
    struct Slot {
        uint64_t frame = 0;
        uint32_t query = 0, written = 0;
        bool open = false, pending = false, overflow = false;
        std::vector<Interval> samples;
    };
    void WriteBoundary() {
        ++mActive->query;
        vkCmdWriteTimestamp(mCommand, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, mPool, mBase + mActive->query);
    }
    void Close() {
        if (!mActive->open) return;
        WriteBoundary(); mActive->samples.back().end = mActive->query; mActive->open = false;
    }
    VkDevice mDevice = VK_NULL_HANDLE;
    VkQueryPool mPool = VK_NULL_HANDLE;
    VkCommandBuffer mCommand = VK_NULL_HANDLE;
    uint32_t mCapacity = 0, mBase = 0, mValidBits = 0;
    double mPeriod = 0;
    std::vector<Slot> mSlots;
    Slot* mActive = nullptr;
};
}
