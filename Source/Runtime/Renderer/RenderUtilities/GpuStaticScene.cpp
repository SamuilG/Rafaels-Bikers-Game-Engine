#include "GpuStaticScene.hpp"
#include "../../Scene/ClusterLodCache.hpp"
#include <array>
#include <chrono>
#include <cstdio>
#include <atomic>
#include <map>
#include <tuple>
#include <thread>

namespace engine {
namespace {

struct Work {
    uint32_t instances = 0;
    bool split = false, copied = false;
    uint32_t base = 0;
    std::vector<ClusterPagePack::Range> locations;
    std::vector<uint32_t> ordered;
    std::vector<Meshlet> leaves;
    ClusterLod lod;
};

// Operate on the source once, before applying any instance transform. Threads
// touch disjoint mesh outputs. Only the render thread allocates GPU buffers.
void PrepareGeometry(const RigidGeometry& geometry, std::vector<Work>& work) {
    std::vector<uint32_t> queue;
    for (uint32_t i = 0; i < work.size(); ++i) {
        const auto& item = work[i];
        const auto triangles = geometry.meshes[i].indices.size() / 3;
        if (item.split || (item.instances && (triangles >= 512 || (item.instances >= 2 && triangles >= 96))))
            queue.push_back(i);
    }
    if (queue.empty()) return;
    using Clock = std::chrono::steady_clock;
    const auto begin = Clock::now();
    std::vector<ClusterLodCacheEntry> entries;
    entries.reserve(queue.size());
    size_t indices = 0;
    for (const auto i : queue) {
        auto& w = work[i];
        entries.push_back({&geometry.meshes[i], w.split, &w.ordered, &w.leaves, &w.lod});
        indices += geometry.meshes[i].indices.size();
    }
    const bool cache = indices >= 100000;
    const auto key = cache ? ClusterLodCacheKey(entries) : 0;
    const auto log = [&](const char* state) {
        const auto ms = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
        std::printf("[ClusterLOD] %s meshes=%zu total_ms=%.3f\n", state, entries.size(), ms);
    };
    if (cache && LoadClusterLodCache(key, entries)) {
        log("hit");
        return;
    }
    std::sort(queue.begin(), queue.end(), [&](uint32_t a, uint32_t b) {
        return geometry.meshes[a].indices.size() > geometry.meshes[b].indices.size();
    });
    std::atomic_size_t cursor = 0;
    auto process = [&] {
        for (;;) {
            const auto j = cursor.fetch_add(1, std::memory_order_relaxed);
            if (j >= queue.size()) break;
            const auto i = queue[j];
            auto& item = work[i];
            const auto& mesh = geometry.meshes[i];
            try {
                if (item.split && BuildMeshlets(mesh, item.ordered, item.leaves))
                    item.lod = BuildClusterLod(mesh, item.ordered, item.leaves);
                else if (!item.split)
                    item.lod = BuildClusterLod(mesh, mesh.indices);
            } catch (const std::bad_alloc&) {
                // A missing proxy is harmless. Its finest representation
                // always has a valid original mesh page.
                item.ordered.clear();
                item.leaves.clear();
                item.lod = {};
            }
        }
    };
    const size_t threads = std::min<size_t>({6, std::thread::hardware_concurrency(), queue.size()});
    std::vector<std::jthread> workers;
    for (size_t i = 1; i < threads; ++i) workers.emplace_back(process);
    process();
    workers.clear();
    if (cache) log(SaveClusterLodCache(key, entries) ? "built" : "uncached");
}

} // namespace

bool GpuStaticScene::Build(const labut2::VulkanContext& context, const labut2::Allocator& allocator,
    VkCommandPool pool, const RigidGeometry& geometry, std::span<const EngineMaterial> materials,
    std::span<const RenderBatch> candidates, std::span<const uint8_t> staticSlots,
    uint32_t maxDraws, uint32_t maxStorage, uint32_t budgetMiB) {
    if (staticSlots.size() != candidates.size() || candidates.size() > maxStorage / sizeof(glm::mat4))
        return false;
    resident.resize(candidates.size());
    sources.resize(candidates.size());
    std::vector<glm::mat4> matrices(candidates.size(), glm::mat4(1.f));
    std::vector<Work> work(geometry.meshes.size());
    RigidDrawOrder order;
    const auto sorted = order.Sort(candidates);
    for (const auto item : sorted) {
        const auto& batch = candidates[item.source];
        if (!staticSlots[item.source] || !batch.entityId || batch.materialInstance || !batch.bounds.Valid() ||
            batch.isSkinned || batch.isPortalClone || batch.mainViewOnly || batch.clipPlane != glm::vec4(0) ||
            item.mesh >= geometry.meshes.size() || item.material >= materials.size() ||
            materials[item.material].RequiresBlending()) continue;
        const auto& mesh = geometry.meshes[item.mesh];
        if (mesh.isSkinned || mesh.indices.empty() || mesh.indices.size() > UINT32_MAX ||
            !geometry.positions[item.mesh].buffer || !geometry.indices[item.mesh].buffer) continue;
        const auto e = batch.bounds.halfExtent;
        const float radius = std::max({e.x, e.y, e.z});
        // Keep the existing broad occluders and HLOD proxies in the depth-producing pass.
        const bool split = radius >= 40.f && mesh.indices.size() >= 4096 * 3 && !mesh.positions.empty();
        if (!split && radius >= 6.f && ((e.x >= 2.f) + (e.y >= 2.f) + (e.z >= 2.f)) >= 2) continue;
        ++work[item.mesh].instances;
        work[item.mesh].split |= split;
        matrices[item.source] = batch.transform;
        resident[item.source] = 1;
        const auto& material = materials[item.material];
        if (material.emissiveTexture < 0 && glm::vec3(material.emissiveFactor) != glm::vec3(0))
            emitterSlots.push_back(item.source);
        sources[item.source] = {batch.transform, batch.entityId, item.mesh, item.material};
        const auto key = uint32_t(batch.entityId);
        if (key < (1u << 22)) {
            if (key >= lookup.size()) lookup.resize(std::max(size_t(key) + 1, lookup.size() * 2), UINT32_MAX);
            lookup[key] = item.source;
        } else sparseLookup[key] = item.source;
        layered |= materials[item.material].fromGltf && materials[item.material].imported.UsesLayers();
    }

    if (std::count(resident.begin(), resident.end(), uint8_t(1)) < 1024 &&
        std::none_of(work.begin(), work.end(), [](const Work& w) { return w.split; })) return false;
    PrepareGeometry(geometry, work);
    // Preserve the P1 representation first. If a device limit or our optional
    // index budget is reached, leave complete trees at full detail.
    const size_t capacity = std::min<size_t>(65535 * 64, maxStorage / sizeof(Task));
    size_t leaves = 0, parents = 0;
    std::vector<uint32_t> partitionData;
    for (auto& w : work) {
        leaves += w.instances * std::max<size_t>(w.leaves.size(), 1);
        if (leaves > capacity || partitionData.size() + w.ordered.size() > UINT32_MAX) return false;
        w.base = uint32_t(partitionData.size());
        partitionData.insert(partitionData.end(), w.ordered.begin(), w.ordered.end());
        std::vector<uint32_t>().swap(w.ordered);
    }
    if (leaves < 1024) return false;
    constexpr size_t extraIndices = (96u << 20) / sizeof(uint32_t);
    const auto indexLimit = std::min<size_t>(UINT32_MAX, partitionData.size() + extraIndices);
    const size_t poolWords = size_t(budgetMiB) * (1u << 18);
    size_t coarseWords = 0;
    for (const auto& w : work) coarseWords += w.lod.indices.size();
    // Small scenes fit without any IO or page table. A large scene may
    // address more virtual geometry than the fully resident P3 budget.
    const bool stream = poolWords && coarseWords > poolWords;
    const auto virtualLimit = (512ull << 20) / sizeof(uint32_t);
    ClusterPagePack packed;
    struct CompactRange { Work* mesh; uint32_t group; };
    std::array<std::vector<CompactRange>, 3> compact;
    size_t available = indexLimit - partitionData.size(), deferred = 0;
    for (auto& w : work) {
        const auto n = w.instances * w.lod.groups.size();
        size_t pinned = 0;
        for (const auto& g : w.lod.groups)
            if (!stream || g.indexCount > ClusterPagePack::Words) pinned += g.indexCount;
        // Next-fit can at most double the logical data size plus one partial page.
        if (n + leaves + parents > capacity || pinned > available ||
            (stream && (packed.data.size() + 2 * (deferred + w.lod.indices.size()) + ClusterPagePack::Words > virtualLimit ||
                partitionData.size() + pinned + poolWords > UINT32_MAX))) {
            w.lod = {};
            continue;
        }
        parents += n;
        available -= pinned;
        w.locations.reserve(w.lod.groups.size());
        for (const auto& g : w.lod.groups) {
            // Small repeated meshes have a chain of up to three variants.
            // Neighbouring objects need a similar level, so keep those
            // levels together instead of fetching all variants of each.
            if (stream && w.leaves.empty() && g.indexCount <= ClusterPagePack::Words &&
                w.lod.groups.size() <= compact.size()) {
                const auto level = uint32_t(w.locations.size());
                compact[level].push_back({&w, level});
                w.locations.emplace_back();
                deferred += g.indexCount;
                continue;
            }
            const auto indices = std::span(w.lod.indices).subspan(g.firstIndex, g.indexCount);
            auto loc = stream ? packed.Append(indices) : ClusterPagePack::Range{};
            if (!loc.page) {
                loc.first = uint32_t(partitionData.size());
                partitionData.insert(partitionData.end(), indices.begin(), indices.end());
            }
            w.locations.push_back(loc);
        }
        if (!stream || !w.leaves.empty()) std::vector<uint32_t>().swap(w.lod.indices);
    }
    for (const auto& level : compact) {
        for (const auto& [mesh, index] : level) {
            const auto& g = mesh->lod.groups[index];
            mesh->locations[index] = packed.Append(std::span(mesh->lod.indices).subspan(g.firstIndex, g.indexCount));
        }
    }
    if (deferred) {
        for (auto& w : work) std::vector<uint32_t>().swap(w.lod.indices);
    }
    // Keep compact leaf copies independent of changes in pool size. Never
    // fill the freed GPU space with unrelated duplicates.
    if (stream) available = std::min(available, size_t(12u << 18));
    // A compact leaf normally uses a model index page, while its parent
    // lives on the partition page. Use the remaining budget to co-locate
    // entire material batches, cheapest first. Copy each shared mesh once.
    struct Batch {
        std::vector<uint32_t> meshes;
        size_t indices = 0;
        bool hasLod = false, packed = false;
    };
    std::vector<Batch> batches(materials.size());
    std::vector<uint32_t> pack;
    for (const auto item : sorted) {
        if (!resident[item.source] || !work[item.mesh].leaves.empty()) continue;
        auto& batch = batches[item.material];
        if (batch.meshes.empty() || batch.meshes.back() != item.mesh) {
            batch.meshes.push_back(item.mesh);
            batch.indices += geometry.meshes[item.mesh].indices.size();
            if (!batch.hasLod && !work[item.mesh].lod.groups.empty()) {
                batch.hasLod = true;
                pack.push_back(item.material);
            }
        }
    }
    std::sort(pack.begin(), pack.end(), [&](uint32_t a, uint32_t b) {
        return batches[a].indices < batches[b].indices;
    });
    for (const auto material : pack) {
        auto& batch = batches[material];
        if (batch.indices > available) break;
        available -= batch.indices;
        batch.packed = true;
        for (const auto mesh : batch.meshes) {
            auto& w = work[mesh];
            if (w.copied) continue;
            w.copied = true;
            w.base = uint32_t(partitionData.size());
            const auto& src = geometry.meshes[mesh].indices;
            partitionData.insert(partitionData.end(), src.begin(), src.end());
        }
    }
    leafCount = uint32_t(leaves);
    taskCount = uint32_t(leaves + parents);
    std::vector<Task> inputs;
    inputs.reserve(taskCount);
    // Both cuts can append into the same indirect counter when their
    // material and buffer bindings match. Allocate the output ranges only
    // after all inputs have been assigned to a run.
    using Bindings = std::tuple<uint32_t, VkBuffer, VkBuffer, VkBuffer, VkBuffer>;
    std::map<Bindings, uint32_t> bindings;
    // Keep all leaves at the front. A disabled LOD pass dispatches only that
    // prefix and does not bind any of the extra material runs.
    for (bool coarse : {false, true}) {
        uint32_t groupBase = leafCount;
        for (const auto item : sorted) {
            if (!resident[item.source]) continue;
            const auto& batch = candidates[item.source];
            const auto& w = work[item.mesh];
            const bool split = !w.leaves.empty();
            if (coarse && w.lod.groups.empty()) continue;
            const bool partitioned = split || coarse || batches[item.material].packed;
            const Bindings key{item.material, geometry.positions[item.mesh].buffer,
                geometry.texCoords[item.mesh].buffer, geometry.normals[item.mesh].buffer,
                partitioned ? VK_NULL_HANDLE : geometry.indices[item.mesh].buffer};
            auto& id = bindings.try_emplace(key, UINT32_MAX).first->second;
            const auto emit = [&](const RenderBounds& box, uint32_t first, uint32_t count,
                                  uint32_t parent, float error, uint32_t page = 0) {
                if (id == UINT32_MAX || runs[id].count == maxDraws) {
                    id = uint32_t(runs.size());
                    runs.push_back({item.mesh, item.material, 0, 0, partitioned});
                }
                auto& run = runs[id];
                const uint32_t vertex = uint32_t(geometry.positions[item.mesh].offset / sizeof(glm::vec3));
                const auto guard = (glm::abs(box.center) + box.halfExtent) *
                    (8.f * std::numeric_limits<float>::epsilon());
                inputs.push_back({box.center, first, box.halfExtent + guard, count,
                    {vertex, item.source, id, 0},
                    parent == ClusterLod::Root ? 0u : groupBase + parent + 1, error, page});
                ++run.count;
            };
            const auto parentOf = [&](size_t i) {
                return w.lod.groups.empty() ? ClusterLod::Root : w.lod.leafParents[i];
            };
            if (coarse) {
                const float scale = ClusterLodScale(batch.transform);
                for (size_t i = 0; i < w.lod.groups.size(); ++i) {
                    const auto& group = w.lod.groups[i];
                    const auto box = TransformBounds(group.center - group.halfExtent, group.center + group.halfExtent, batch.transform);
                    const auto loc = w.locations[i];
                    emit(box, loc.first, group.indexCount, group.parent, group.error * scale, loc.page);
                }
            } else if (split) {
                for (size_t i = 0; i < w.leaves.size(); ++i) {
                    const auto& part = w.leaves[i];
                    const auto box = TransformBounds(part.center - part.halfExtent, part.center + part.halfExtent, batch.transform);
                    emit(box, w.base + part.firstIndex, part.indexCount, parentOf(i), 0);
                }
            } else {
                emit(batch.bounds, partitioned ? w.base : uint32_t(geometry.indices[item.mesh].offset / sizeof(uint32_t)),
                    uint32_t(geometry.meshes[item.mesh].indices.size()), parentOf(0), 0);
            }
            groupBase += uint32_t(w.lod.groups.size());
        }
        if (!coarse) leafRuns = uint32_t(runs.size());
    }
    if (inputs.size() != taskCount) return false;
    uint32_t offset = 0;
    for (auto& run : runs) {
        run.first = offset;
        offset += run.count;
    }
    for (auto& child : inputs) {
        child.draw.w = runs[child.draw.z].first;
        if (!child.parent) continue;
        // The nearest-depth test must stay monotone even after transforming
        // loose source bounds or rounding differently on neighbouring levels.
        auto& parent = inputs[child.parent - 1];
        const auto envelope = glm::abs(parent.center - child.center) + child.halfExtent;
        parent.halfExtent = glm::max(parent.halfExtent, envelope * (1.f + 8.f * std::numeric_limits<float>::epsilon()));
        parent.error = std::max(parent.error, child.error);
    }
    if (!packed.data.empty()) {
        packed.Pad();
        const auto pages = uint32_t(packed.data.size() / ClusterPagePack::Words);
        const auto slots = std::min(pages, uint32_t(poolWords / ClusterPagePack::Words));
        if (partitionData.size() + size_t(slots) * ClusterPagePack::Words > UINT32_MAX) return false;
        pagePool.emplace(pages, slots, uint32_t(partitionData.size()));
        pageSource.emplace(std::move(packed.data));
    }
    const VkDeviceSize poolBytes = pagePool ? pagePool->Stats().capacityPages * ClusterPagePool::PageBytes : 0;
    indexBytes = partitionData.size() * sizeof(uint32_t) + poolBytes;
    if (parents) std::printf("[ClusterLOD] leaves=%u groups=%zu runs=%u/%zu index_mib=%.2f pages=%u/%u source=%s\n",
        leafCount, parents, leafRuns, runs.size(), double(indexBytes) / 1048576.,
        pagePool ? pagePool->Stats().capacityPages : 0, Pages(), !pageSource ? "pinned" : pageSource->OnDisk() ? "disk" : "RAM");
    labut2::UploadBatch uploads(context, pool, allocator);
    transforms = uploads.UploadBuffer(matrices.data(), matrices.size() * sizeof(glm::mat4),
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    tasks = uploads.UploadBuffer(inputs.data(), inputs.size() * sizeof(Task), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    if (!partitionData.empty()) {
        partitionIndices = uploads.UploadBuffer(partitionData.data(),
            partitionData.size() * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT, poolBytes);
    } else if (poolBytes) {
        partitionIndices = labut2::create_buffer(allocator, poolBytes,
            VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
    }
    uploads.Finish();
    return true;
}

} // namespace engine
