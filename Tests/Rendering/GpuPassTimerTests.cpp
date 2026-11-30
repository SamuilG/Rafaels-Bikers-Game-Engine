#include "Runtime/Rhi/GpuPassTimer.hpp"
#include "Runtime/Renderer/FrameGraphCapture.hpp"
#include <cstring>
#include <iostream>

namespace labut2 { VulkanContext::VulkanContext() = default; VulkanContext::~VulkanContext() = default; }
namespace {
void Require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
uint32_t bits = 32, created = 0, resetFirst = 0, resetCount = 0, reads = 0, destroyed = 0;
bool available = true;
VkQueryResultFlags readFlags = 0;
std::vector<uint32_t> writes;
void VKAPI_CALL Families(VkPhysicalDevice, uint32_t* count, VkQueueFamilyProperties* data) {
    *count = 1; if (data) { data[0] = {}; data[0].timestampValidBits = bits; }
}
void VKAPI_CALL Properties(VkPhysicalDevice, VkPhysicalDeviceProperties* data) { *data = {}; data->limits.timestampPeriod = 1000; }
VkResult VKAPI_CALL Create(VkDevice, const VkQueryPoolCreateInfo* info, const VkAllocationCallbacks*, VkQueryPool* pool) {
    created = info->queryCount; *pool = (VkQueryPool)uintptr_t(1); return VK_SUCCESS;
}
void VKAPI_CALL Destroy(VkDevice, VkQueryPool, const VkAllocationCallbacks*) { ++destroyed; }
void VKAPI_CALL Reset(VkCommandBuffer, VkQueryPool, uint32_t first, uint32_t count) { resetFirst = first; resetCount = count; }
void VKAPI_CALL Write(VkCommandBuffer, VkPipelineStageFlagBits stage, VkQueryPool, uint32_t query) {
    Require(stage == (query == resetFirst ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT), "Incorrect timestamp checkpoint stage");
    writes.push_back(query);
}
VkResult VKAPI_CALL Read(VkDevice, VkQueryPool, uint32_t first, uint32_t count, size_t size, void* output, VkDeviceSize stride, VkQueryResultFlags flags) {
    ++reads; readFlags = flags; Require(first == resetFirst && size == count * stride, "Read escaped the completed frame slot");
    for (uint32_t i = 0; i < count; ++i) {
        const uint64_t values[]{uint64_t(i) * 100, available ? 1ull : 0ull};
        std::memcpy(static_cast<char*>(output) + i * stride, values, sizeof(values));
    }
    return available ? VK_SUCCESS : VK_NOT_READY;
}
}
extern "C" {
PFN_vkGetPhysicalDeviceQueueFamilyProperties vkGetPhysicalDeviceQueueFamilyProperties = Families;
PFN_vkGetPhysicalDeviceProperties vkGetPhysicalDeviceProperties = Properties;
PFN_vkCreateQueryPool vkCreateQueryPool = Create;
PFN_vkDestroyQueryPool vkDestroyQueryPool = Destroy;
PFN_vkCmdResetQueryPool vkCmdResetQueryPool = Reset;
PFN_vkCmdWriteTimestamp vkCmdWriteTimestamp = Write;
PFN_vkGetQueryPoolResults vkGetQueryPoolResults = Read;
}
int main() try {
    labut2::VulkanContext context; labut2::GpuPassTimer timer;
    Require(timer.Initialize(context, 2, 2) && created == 8, "Pass query capacity or slot allocation is incorrect");
    Require(!timer.ConsumeCompleted(1) && reads == 0, "Unsubmitted queries were read");
    timer.Begin(VK_NULL_HANDLE, 1, 101); timer.Pass(7); timer.Pass(8); timer.Pass(9); timer.Pass(10, false); timer.End();
    Require(resetFirst == 4 && resetCount == 4 && writes == std::vector<uint32_t>({4,5,6,7}), "Pass overflow exceeded its query slice");
    timer.Submitted(1); auto result = timer.ConsumeCompleted(1);
    Require(result && result->frame == 101 && result->overflow && result->passes.size() == 2, "Overflow lost valid timing intervals");
    Require(result->totalMs && std::abs(*result->totalMs - .3) < 1e-8 && result->passes[0].pass == 7 && std::abs(result->passes[1].milliseconds - .1) < 1e-8, "Timestamp intervals or conversion are incorrect");
    Require(!(readFlags & VK_QUERY_RESULT_WAIT_BIT) && !timer.ConsumeCompleted(1), "Profiler waited or consumed the same slot twice");
    writes.clear(); timer.Begin(VK_NULL_HANDLE, 0, 102); timer.Pass(0); timer.End(); timer.Submitted(0); available = false;
    result = timer.ConsumeCompleted(0); Require(result && !result->totalMs && result->passes.empty(), "Unavailable queries became zero-duration samples");
    timer.Begin(VK_NULL_HANDLE, 0, 103); timer.Pass(0); timer.End(); timer.Submitted(0); timer.DiscardPending();
    Require(!timer.ConsumeCompleted(0), "Discarded transition samples survived");
    engine::FrameGraph graph; graph.Begin("Hook", 1);
    graph.recording.owner = &timer; graph.recording.pass = [](void* owner, uint32_t id, bool measured) { static_cast<labut2::GpuPassTimer*>(owner)->Pass(id, measured); };
    auto snapshot = graph; Require(!snapshot.recording.owner && !snapshot.recording.pass, "A frozen snapshot retained live GPU callbacks");
    graph.Compile(); Require(!graph.recording.pass, "Compile did not detach recording callbacks");
    timer.Shutdown(); Require(destroyed == 1, "Query pool lifetime is incorrect");
    bits = 0; Require(!timer.Initialize(context, 2), "Unsupported timestamp queues were enabled");
    std::cout << "PASS per-slot checkpoints, overflow, nonblocking availability, exact frame IDs, discard, snapshot isolation and unsupported queues\n";
    return 0;
} catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
