#pragma once

#include "../../Rhi/error.hpp"
#include "../../Rhi/vkbuffer.hpp"
#include "../../Scene/model_loader/engine_model.hpp"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <span>

namespace engine {

// Stable two-pass bucketing for dense model slots. Sparse worlds with a small
// visible subset use a comparison sort to avoid clearing a huge count array.
class RigidDrawOrder {
public:
    struct Item { uint32_t mesh, material, source; };

    template<class Draws>
    std::span<const Item> Sort(const Draws& draws) {
        items.clear();
        uint32_t maxMesh = 0, maxMaterial = 0;
        for (uint32_t i = 0; i < draws.size(); ++i) {
            const auto& draw = draws[i];
            items.push_back({draw.meshIndex, draw.materialIndex, i});
            maxMesh = std::max(maxMesh, draw.meshIndex);
            maxMaterial = std::max(maxMaterial, draw.materialIndex);
        }
        if (items.size() < 2) return items;
        if (std::max(maxMesh, maxMaterial) > 4 * items.size()) {
            std::sort(items.begin(), items.end(), [](Item a, Item b) {
                if (a.material != b.material) return a.material < b.material;
                if (a.mesh != b.mesh) return a.mesh < b.mesh;
                return a.source < b.source;
            });
        } else {
            scratch.resize(items.size());
            Bucket(items, scratch, &Item::mesh, maxMesh);
            Bucket(scratch, items, &Item::material, maxMaterial);
        }
        return items;
    }
private:
    std::vector<Item> items, scratch;
    std::vector<uint32_t> starts;

    void Bucket(const std::vector<Item>& src, std::vector<Item>& dst, uint32_t Item::*member, uint32_t last) {
        starts.assign(size_t(last) + 1, 0);
        for (const auto& item : src) ++starts[item.*member];
        uint32_t offset = 0;
        for (auto& start : starts) {
            const uint32_t size = start;
            start = offset;
            offset += size;
        }
        for (const auto& item : src) dst[starts[item.*member]++] = item;
    }
};

struct RigidGeometry {
    std::span<const labut2::Buffer> positions, texCoords, normals, indices;
    std::span<const EngineMesh> meshes;
};

// One stream per fence slot. Transforms and indirect arguments occupy disjoint
// regions of one persistent mapping. Nothing is overwritten while in flight.
class RigidDrawStream {
public:
    static constexpr uint32_t minimumBatch = 16;

    void Begin(const labut2::Allocator& allocator, size_t budget, uint32_t maxDrawCount) {
        calls = written = 0;
        commands.clear();
        limit = maxDrawCount;
        if (budget < minimumBatch || budget > UINT32_MAX) {
            if (capacity > 65536) *this = {};
            limit = 0;
            return;
        }
        if (capacity >= budget && capacity <= std::max<size_t>(65536, budget * 4)) return;
        const VkDeviceSize next = (budget + 1023ull) & ~1023ull;
        try {
            auto replacement = labut2::create_buffer(allocator, next * (sizeof(glm::mat4) + sizeof(Command)),
                VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
            VmaAllocationInfo info{};
            vmaGetAllocationInfo(allocator.allocator, replacement.allocation, &info);
            if (!info.pMappedData) { limit = 0; return; }
            storage = std::move(replacement);
            mapped = static_cast<std::byte*>(info.pMappedData);
            capacity = next;
        } catch (const labut2::Error&) {
            // Instancing is optional. Keep the original direct draw path on OOM.
            limit = 0;
        }
    }

    bool Fits(size_t count) const {
        return limit && count >= minimumBatch && count <= capacity - written;
    }

    uint32_t CallCount() const { return calls; }
    uint32_t CommandCount() const { return static_cast<uint32_t>(commands.size()); }
    uint32_t InstanceCount() const { return written; }

    // A CPU mirror permits inspecting recorded indirect commands without
    // mapping device memory for reads or waiting for a GPU readback.
    const VkDrawIndexedIndirectCommand* Commands(VkBuffer buffer, VkDeviceSize offset) const {
        if (buffer != storage.buffer || offset < CommandBase()) return nullptr;
        const auto relative = offset - CommandBase();
        const auto index = relative / sizeof(Command);
        return relative % sizeof(Command) || index >= commands.size() ? nullptr : commands.data() + index;
    }

    template<bool Shadow, class Draws, class Transform, class BindMaterial>
    void Draw(VkCommandBuffer cmd, VkPipeline pipeline, const RigidGeometry& geometry, const Draws& draws,
              Transform transform, BindMaterial bindMaterial) {
        const auto sorted = order.Sort(draws);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        const VkDeviceSize zeros[4]{};
        size_t i = 0;
        while (i < sorted.size()) {
            const auto material = sorted[i].material;
            const auto firstMesh = sorted[i].mesh;
            const auto page = geometry.positions[firstMesh].buffer;
            const auto firstCommand = commands.size();
            // A position page owns exactly one matching UV, normal and index
            // page. Bind the page base and address each mesh in the command.
            const VkBuffer buffers[]{page, geometry.texCoords[firstMesh].buffer,
                Shadow ? storage.buffer : geometry.normals[firstMesh].buffer, storage.buffer};
            vkCmdBindVertexBuffers(cmd, 0, Shadow ? 3 : 4, buffers, zeros);
            vkCmdBindIndexBuffer(cmd, geometry.indices[firstMesh].buffer, 0, VK_INDEX_TYPE_UINT32);
            bindMaterial(material);
            do {
                const auto mesh = sorted[i].mesh;
                const uint32_t firstInstance = written;
                do {
                    const auto& matrix = transform(draws[sorted[i].source]);
                    std::memcpy(mapped + sizeof(glm::mat4) * written, &matrix, sizeof(glm::mat4));
                    ++written;
                    ++i;
                } while (i < sorted.size() && sorted[i].mesh == mesh && sorted[i].material == material);
                commands.push_back({static_cast<uint32_t>(geometry.meshes[mesh].indices.size()), written - firstInstance,
                    static_cast<uint32_t>(geometry.indices[mesh].offset / sizeof(uint32_t)),
                    static_cast<int32_t>(geometry.positions[mesh].offset / sizeof(glm::vec3)), firstInstance});
            } while (i < sorted.size() && sorted[i].material == material &&
                     geometry.positions[sorted[i].mesh].buffer == page);

            for (size_t first = firstCommand; first < commands.size();) {
                const auto n = static_cast<uint32_t>(std::min<size_t>(commands.size() - first, limit));
                vkCmdDrawIndexedIndirect(cmd, storage.buffer, CommandBase() + first * sizeof(Command), n, sizeof(Command));
                ++calls;
                first += n;
            }
        }
    }

    // Host writes before queue submission are visible to both indirect and
    // vertex-input reads. Explicitly flush non-coherent memory as well.
    void Flush(const labut2::Allocator& allocator) const {
        if (commands.empty()) return;
        const VkDeviceSize size = commands.size() * sizeof(Command);
        std::memcpy(mapped + CommandBase(), commands.data(), size);
        if (vmaFlushAllocation(allocator.allocator, storage.allocation, 0, written * sizeof(glm::mat4)) != VK_SUCCESS ||
            vmaFlushAllocation(allocator.allocator, storage.allocation, CommandBase(), size) != VK_SUCCESS)
            throw labut2::Error("Failed to flush the rigid draw stream");
    }

private:
    using Command = VkDrawIndexedIndirectCommand;
    static_assert(sizeof(glm::mat4) == 64 && sizeof(Command) == 20);
    VkDeviceSize CommandBase() const { return capacity * sizeof(glm::mat4); }
    labut2::Buffer storage;
    std::byte* mapped = nullptr;
    VkDeviceSize capacity = 0;
    uint32_t calls = 0, written = 0, limit = 0;
    RigidDrawOrder order;
    std::vector<Command> commands;
};

class GpuStaticDraw;
struct RigidInstancing {
    RigidDrawStream& stream;
    VkPipeline forward, shadow;
    GpuStaticDraw* gpuStatic = nullptr;
};

} // namespace engine
