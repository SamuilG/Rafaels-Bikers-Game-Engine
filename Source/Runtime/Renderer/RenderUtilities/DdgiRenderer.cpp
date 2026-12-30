#include "DdgiRenderer.hpp"
#include "../../UserState/RenderSettings.hpp"
#include "DdgiLocalSchedule.hpp"
#include "DdgiCachePolicy.hpp"
#include "DdgiSkinning.hpp"
#include <chrono>
#include <bit>
#include "FullscreenEffectPipeline.hpp"
#include "../FrameGraphCapture.hpp"
#include "../../Rhi/descriptors.hpp"
#include "../../Rhi/vkbuffer.hpp"
#include "../../Scene/RenderBatch.hpp"
#include "../../Scene/model_loader/engine_model.hpp"
#include <algorithm>
#include <glm/packing.hpp>
#include <array>
#include <cmath>
#include <cstring>
#include <numeric>

namespace engine {
namespace {
constexpr auto kCompute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
constexpr auto kFragment = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
constexpr auto kVertex = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
constexpr auto kCopy = VK_PIPELINE_STAGE_2_COPY_BIT;
constexpr auto kClear = VK_PIPELINE_STAGE_2_CLEAR_BIT;
constexpr VkShaderStageFlags kGraphics = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr VkShaderStageFlags kPushStages = kGraphics | VK_SHADER_STAGE_COMPUTE_BIT;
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
    glm::uvec4 workList[DdgiSettings::kMaxBudget / 4];
    glm::vec4 sky, eye;
    AtmosphereData atmosphere;
    VkDeviceAddress cutouts;
    std::uint32_t skinMask;
    float skinResponse;
    glm::mat4 diPreviousVP;
    glm::vec4 diRows;
    glm::uvec4 diOptions;
    VkDeviceAddress diBuffer;
    std::uint32_t diCells, diHistory;
    glm::vec4 diTuning; // Minimum candidates, adaptive, energy correction, history recovery.
};
struct Composite {
    glm::mat4 inverseVP;
    glm::uvec4 flags;
};
static_assert(offsetof(Parameters, lights) == 224 && offsetof(Parameters, workList) == 1248 &&
    offsetof(Parameters, sky) == 5344 && offsetof(Parameters, atmosphere) == 5376 &&
    offsetof(Parameters, cutouts) == 5440 && offsetof(Parameters, diPreviousVP) == 5456 &&
    offsetof(Parameters, diBuffer) == 5552 && offsetof(Parameters, diTuning) == 5568 &&
    sizeof(Parameters) == 5584 && sizeof(Composite) == 80);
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
    return std::array{in.depth, in.normal, in.mask, in.albedo, in.emission, in.scene, in.ao, in.material};
}

lut::Pipeline Compute(VkDevice device, VkPipelineLayout layout, const char* path, bool adaptive = false, bool enhanced = false, bool stable = false) {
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
    // Keep the legacy shader specialization independent of the adaptive loops.
    const VkBool32 enabled[]{VK_TRUE, enhanced ? VK_TRUE : VK_FALSE, stable ? VK_TRUE : VK_FALSE};
    const VkSpecializationMapEntry entries[]{{0, 0, sizeof(VkBool32)}, {1, sizeof(VkBool32), sizeof(VkBool32)},
        {2, 2 * sizeof(VkBool32), sizeof(VkBool32)}};
    const VkSpecializationInfo specialization{3, entries, sizeof(enabled), enabled};
    if (adaptive) compute.stage.pSpecializationInfo = &specialization;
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

struct MaterialEntries {
    lut::Buffer gpu;
    std::vector<DdgiMaterial> records;

    void Update(const lut::Allocator& allocator, std::vector<DdgiMaterial> next, VkDeviceSize maxStorage) {
        if (!gpu.buffer || records.size() != next.size()) {
            gpu = Upload(allocator, next, maxStorage);
        } else {
            // Compare the CPU mirror of this retired buffer, not the last
            // submitted frame. Coalesce neighboring dirty blocks into one copy.
            constexpr std::size_t block = 128;
            std::size_t first = next.size();
            for (std::size_t i = 0; i < next.size(); i += block) {
                const auto end = std::min(i + block, next.size());
                const bool dirty = std::memcmp(records.data() + i, next.data() + i,
                    (end - i) * sizeof(DdgiMaterial)) != 0;
                if (dirty && first == next.size()) first = i;
                if (first < next.size() && (!dirty || end == next.size())) {
                    const auto count = (dirty ? end : i) - first;
                    Check(vmaCopyMemoryToAllocation(allocator.allocator, next.data() + first, gpu.allocation,
                        first * sizeof(DdgiMaterial), count * sizeof(DdgiMaterial)), "material update");
                    first = next.size();
                }
            }
        }
        records = std::move(next);
    }
};

struct Materials {
    MaterialEntries entries;
    // In-flight frames retain their own instance table. The texture/light
    // buffer is immutable and may be shared across several such tables.
    std::shared_ptr<lut::Buffer> texels;
    std::shared_ptr<const DdgiMaterialCache> cache;
    VkDeviceSize bytes{}, texelBytes{};
    std::uint32_t emitterCount{};
    bool sampleEmitters{};
};

struct Grid {
    glm::vec3 origin, spacing;
    glm::uvec3 counts;
    glm::vec2 axis;
    glm::vec3 sceneMin, sceneMax;
    bool large;
    float cacheScale{};
    bool operator==(const Grid&) const = default;
};

// Beyond this spacing a single cell can straddle an entire street. Keep
// the broad field for distant receivers and apply nearScale to this limit.
constexpr float kLocalSpacing = 8.f;
// Lowering probe counts alone should not opt a room into a second volume.
constexpr float kLargeExtent = 128.f;

// Compute the 2nd and 98th percentile independently so tall isolated
// meshes cannot stretch every column. Below 50 samples keep both extrema.
struct HeightSamples {
    std::vector<float> bottoms, tops;
    void Add(const RenderBounds& box) {
        bottoms.push_back(box.center.y - box.halfExtent.y);
        tops.push_back(box.center.y + box.halfExtent.y);
    }
    glm::vec2 Range() {
        const auto trim = bottoms.size() / 50;
        const auto lower = bottoms.begin() + trim;
        const auto upper = tops.end() - 1 - trim;
        std::nth_element(bottoms.begin(), lower, bottoms.end());
        std::nth_element(tops.begin(), upper, tops.end());
        return {*lower, *upper};
    }
};

Grid Fit(const DdgiSettings& settings, std::span<const RenderBatch* const> batches, const EngineModel& model, bool cache) {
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
    const auto span = glm::vec3(counts) - 1.f + 2.f * margin;
    const auto sceneMin = center - size * 0.5f, sceneMax = center + size * 0.5f;
    const bool large = settings.autoBounds && settings.adaptLargeScenes &&
        glm::any(glm::greaterThan(size, glm::vec3(kLargeExtent))) &&
        glm::any(glm::greaterThan(size / span, glm::vec3(kLocalSpacing)));
    auto lo = sceneMin, hi = sceneMax;
    ddgi::CacheDensity density;
    if (large) {
        // Keep one guard cell at either end and retain the original bounds
        // for the moving grid and long rays. Fit already found a valid box.
        HeightSamples heights;
        for (const auto* batch : batches) {
            if (!batch->bounds.Valid()) continue;
            heights.Add(batch->bounds);
            if (cache) density.Add(batch->bounds);
        }
        const auto range = heights.Range();
        const float guard = std::max(kLocalSpacing, (range.y - range.x) / std::max(1.f, span.y - 2.f));
        lo.y = std::max(lo.y, range.x - guard);
        hi.y = std::min(hi.y, range.y + guard);
    }
    const glm::vec3 spacing = (large ? hi - lo : size) / span;
    return {lo + spacing * margin, spacing, counts, axis, sceneMin, sceneMax, large,
        cache && large ? density.Scale(counts) : 0.f};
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
    glm::vec2 localHeight{};

    // Refit only when entering a new horizontal column. Use nearby bounds,
    // not the highest point anywhere in the level, when looking down from
    // outside the scene. Ignore city-wide merged meshes spanning many floors.
    void FitHeight(std::span<const RenderBatch* const> batches, const Grid& grid,
                   glm::vec3 center, glm::vec3 radius) {
        const auto axis = grid.axis;
        const glm::vec2 worldCenter(axis.x * center.x - axis.y * center.z,
            axis.y * center.x + axis.x * center.z);
        const auto a = glm::abs(axis);
        const glm::vec2 extent(a.x * radius.x + a.y * radius.z, a.y * radius.x + a.x * radius.z);
        HeightSamples heights;
        for (const auto* batch : batches) {
            const auto& b = batch->bounds;
            if (!b.Valid() || std::abs(b.center.x - worldCenter.x) > b.halfExtent.x + extent.x ||
                std::abs(b.center.z - worldCenter.y) > b.halfExtent.z + extent.y) continue;
            if (b.halfExtent.y > radius.y && b.halfExtent.x > 2 * extent.x && b.halfExtent.z > 2 * extent.y)
                continue;
            heights.Add(b);
        }
        localHeight = heights.bottoms.empty() ? glm::vec2(grid.sceneMin.y, grid.sceneMax.y) : heights.Range();
    }

    void Locate(Parameters& params, const Grid& grid, glm::vec3 focus, float newScale,
                  std::uint32_t stride, bool reset, DdgiStatus& status, std::span<const RenderBatch* const> batches) {
        const auto n = params.revision.w;
        const glm::ivec3 dims(grid.counts);
        const auto spacing = (grid.large ? glm::min(grid.spacing, glm::vec3(kLocalSpacing)) : grid.spacing) * newScale;
        status.nearSpacing = {spacing.x, spacing.y, spacing.z};
        const auto halfSpan = (glm::vec3(grid.counts) - 1.f) * 0.5f;
        const auto center = grid.origin + grid.spacing * halfSpan;
        const glm::vec3 anchor(glm::dot(glm::vec2(focus.x, focus.z), grid.axis), focus.y,
            focus.z * grid.axis.x - focus.x * grid.axis.y);
        const bool rescale = scale != newScale;
        // Avoid repeatedly swapping a slab when hovering near a snap plane.
        const auto snap = [&](float cell, int previous) {
            return !reset && !rescale && std::abs(cell - previous) < 0.6f ? previous : int(std::round(cell));
        };
        // A city block may span just one coarse cell. Widen the horizontal
        // crossfade, keeping the central half of a normal grid at full detail.
        const float blend = grid.large ? std::clamp(0.5f * std::min(halfSpan.x, halfSpan.z), 1.75f, 3.25f) : 1.75f;
        glm::vec3 continuous;
        if (grid.large) {
            // Include the ground and boundary walls in the interior of the
            // blend envelope. A snapped last row must not cut off the floor.
            const auto inset = glm::max(halfSpan - glm::vec3(blend, 1.75f, blend), glm::vec3(0)) * spacing;
            const auto mid = (grid.sceneMin + grid.sceneMax) * 0.5f;
            const auto target = glm::clamp(anchor, glm::min(mid, grid.sceneMin + inset),
                glm::max(mid, grid.sceneMax - inset));
            continuous = (target - center) / spacing;
            const int x = snap(continuous.x, offset.x), z = snap(continuous.z, offset.z);
            if (reset || rescale || x != offset.x || z != offset.z)
                FitHeight(batches, grid, center + glm::vec3(x, 0, z) * spacing, halfSpan * spacing);
            const float middle = (localHeight.x + localHeight.y) * 0.5f;
            const float height = std::clamp(target.y, std::min(middle, localHeight.x + inset.y),
                std::max(middle, localHeight.y - inset.y));
            continuous.y = (height - center.y) / spacing.y;
        } else {
            const auto limit = glm::floor((halfSpan + params.basis.z) * (1.f / newScale - 1.f));
            continuous = glm::clamp((anchor - center) / spacing, -limit, limit);
        }
        glm::ivec3 next;
        for (int a = 0; a < 3; ++a) next[a] = snap(continuous[a], offset[a]);
        const auto movement = rescale ? dims : next - offset;
        offset = next;
        scale = newScale;
        const auto ring = ((offset % dims) + dims) % dims;
        params.fine = glm::vec4(center + (glm::vec3(offset) - halfSpan) * spacing, scale);
        params.ring = glm::ivec4(ring, 0);
        params.shift = glm::ivec4(movement, 0);
        params.blendCenter = glm::vec4(continuous - glm::vec3(offset), blend);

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
            const auto slot = params.revision.z + i;
            params.workList[slot / 4][slot % 4] = (n + id) | (std::uint32_t(samples[id] & 127u) << 16);
            samples[id] = (samples[id] & 127u) + 1u;
        }
        status.nearValid = valid;
    }
};

// The ray scene compacts the contiguous rigid snapshot in slot order. Cache
// only values, never retain batch pointers across snapshot changes.
struct LocalSchedule {
    ddgi::LocalQueue fixed, nearLayer;
    ddgi::CachePriority fixedPriority, nearPriority;
    std::uint64_t scrollEpoch{};
    std::vector<std::uint8_t> samples;
    std::vector<RenderBounds> previous;

    void Snapshot(const RayQueryScene::Inputs& rays, std::uint32_t n, bool detail) {
        fixed.Reset(n);
        nearLayer.Reset(detail ? n : 0u);
        previous.resize(rays.batches.size());
        for (std::size_t i = 0; i < previous.size(); ++i) previous[i] = rays.batches[i]->bounds;
    }

    // Switching from a live cyclic walk does not invalidate irradiance or
    // restart the sky hand-off. Recover each fixed probe's next sample phase.
    void Start(std::uint32_t n, std::uint32_t stride, std::uint32_t cursor, std::uint32_t sweep) {
        samples.assign(n, 0);
        for (std::uint32_t i = 0; i < n; ++i) {
            const auto visits = sweep + std::uint32_t(i < cursor);
            if (visits) samples[(i * stride) % n] = std::uint8_t(((visits - 1) & 127u) + 1u);
        }
    }

    bool Mark(const RenderBounds& box, const Grid& grid, const Parameters& params, const DdgiStatus& status,
              float radius, std::uint32_t& remaining, bool skin, bool primary = false, bool lightOnly = false) {
        const ddgi::LayerMapping base{grid.origin, grid.spacing, grid.counts, {}, grid.axis, grid.large};
        const ddgi::LayerMapping detail{glm::vec3(params.fine),
            {status.nearSpacing[0], status.nearSpacing[1], status.nearSpacing[2]},
            grid.counts, glm::uvec3(params.ring), grid.axis, grid.large};
        return fixed.Mark(base, box, radius, remaining, skin, primary, lightOnly) &&
            (!status.nearCount || nearLayer.Mark(detail, box, radius, remaining, skin, primary, lightOnly));
    }

    bool MarkLight(const RenderBounds& box, const Grid& grid, const Parameters& params,
                   const DdgiStatus& status, std::uint32_t& remaining) {
        // Include both trilinear support endpoints without running placement.
        return Mark(box, grid, params, status, 1.f, remaining, false, false, true);
    }

    bool Track(const RayQueryScene::Inputs& rays, const Grid& grid, const Parameters& params,
               const DdgiStatus& status, float radius) {
        if (rays.layoutChanged || rays.moved.empty() || previous.size() != rays.batches.size()) return false;
        // Bound CPU work even if thousands of objects move at once. A global
        // revision still rechecks placement within the usual GPU budget.
        std::uint32_t remaining = 65536;
        if (rays.moved.size() > 2048) return false;
        auto mark = [&](const RenderBounds& b) {
            return Mark(b, grid, params, status, radius, remaining, false);
        };
        for (const auto* batch : rays.moved) {
            const auto pos = std::lower_bound(rays.batches.begin(), rays.batches.end(), batch);
            if (pos == rays.batches.end() || *pos != batch) return false;
            auto& old = previous[pos - rays.batches.begin()];
            const auto& box = batch->bounds;
            if (!mark(old) || ((old.center != box.center || old.halfExtent != box.halfExtent) && !mark(box)))
                return false;
            old = box;
        }
        return true;
    }
};

// The live sun advances every frame, while diffuse IBL and sky misses follow
// completed captures. Compare each to its own previous sample, never to one
// another. Reserve history rejection for cuts and large lighting edits.
bool ContinuousSky(const AtmosphereData& a, const AtmosphereData& b) {
    return a.sun.w > 0.f && b.sun.w > 0.f &&
        glm::dot(glm::vec3(a.sun), glm::vec3(b.sun)) > 0.7071f && // Less than 45 degrees.
        glm::all(glm::lessThan(glm::abs(a.scattering - b.scattering), glm::vec4(1.f))) &&
        std::abs(a.clouds.x - b.clouds.x) < 0.4f && std::abs(a.clouds.y - b.clouds.y) < 1.f;
}

bool CastsCloudShadows(const AtmosphereData& a) {
    return a.sun.y > 0.f && a.clouds.x > 0.f && a.clouds.y > 0.f && a.clouds.w > 0.f;
}

// Ignore camera matrices, raster shadow assignments and specular-only edits.
// Only the light inputs actually used by the diffuse trace can trigger a response.
struct LightingState {
    std::uint32_t count{};
    GpuLight lights[16]{};
    glsl::EnvironmentParameters environment{};
    AtmosphereData atmosphere{};
    struct Changes {
        bool source{}, localMotion{}, skyMotion{};
    };
    // Queue both endpoints before Update replaces the old light table.
    // Bound each hot region in cells as well as metres. A long-range
    // headlight should not evict every other dirty cell on every frame.
    bool QueueCacheLights(LocalSchedule& schedule, const Grid& grid, const Parameters& params,
                          const DdgiStatus& status) const {
        std::uint32_t visits = 1024;
        const glm::vec3 step = status.nearCount
            ? glm::vec3(status.nearSpacing[0], status.nearSpacing[1], status.nearSpacing[2]) : grid.spacing;
        const auto mark = [&](const GpuLight& lamp) {
            if (lamp.position.w == float(LightType::Directional) || lamp.color.w <= 0.f || !visits) return;
            const glm::vec3 half = glm::min(step, glm::vec3(lamp.direction.w * .35f));
            schedule.MarkLight({glm::vec3(lamp.position), half}, grid, params, status, visits);
        };
        bool abrupt = false;
        for (std::uint32_t i = 0; i < std::max(count, params.work.w); ++i) {
            const auto old = i < count ? lights[i] : GpuLight{};
            const auto next = i < params.work.w ? params.lights[i] : GpuLight{};
            const bool spot = next.position.w == float(LightType::Spot);
            if (old.position == next.position && old.color == next.color && old.direction.w == next.direction.w &&
                (!spot || (old.direction == next.direction && glm::vec2(old.params) == glm::vec2(next.params)))) continue;
            const auto a = glm::vec3(old.color) * old.color.w, b = glm::vec3(next.color) * next.color.w;
            abrupt |= glm::length(a - b) > .35f * std::max(glm::length(a), glm::length(b)) + .01f;
            mark(next);
            if (next.color.w <= 0.f || old.position != next.position || old.direction.w > next.direction.w)
                mark(old);
        }
        return abrupt;
    }

    Changes Update(const Parameters& params, bool unifiedLighting) {
        auto diffuse = params.environment;
        diffuse.scalesRotation.z = 0.f; // Specular IBL.
        // Unified sky is wholly probe-traced. Its gain applies at the
        // receiver, after the radiance cache, even when it is zero.
        if (unifiedLighting) diffuse.scalesRotation.y = 0.f;
        Changes changed;
        changed.source = count != params.work.w ||
            environment.scalesRotation != diffuse.scalesRotation ||
            environment.tintSaturation != diffuse.tintSaturation;
        environment = diffuse;
        count = params.work.w;
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto& source = params.lights[i];
            auto& old = lights[i];
            const bool sun = source.position.w == float(LightType::Directional);
            const bool spot = source.position.w == float(LightType::Spot);
            if (i == 0 && sun && old.position.w == source.position.w &&
                (atmosphere.sun.w > 0.f || params.atmosphere.sun.w > 0.f)) {
                const auto& next = params.atmosphere;
                const bool shadows = (CastsCloudShadows(atmosphere) || CastsCloudShadows(next)) &&
                    (atmosphere.clouds != next.clouds || glm::vec2(atmosphere.wind) != glm::vec2(next.wind));
                if ((source.color.w > 0.f || old.color.w > 0.f) &&
                    (source.color != old.color || source.position != old.position || shadows ||
                        next.sun.w != atmosphere.sun.w)) {
                    if (ContinuousSky(atmosphere, next) && std::abs(source.color.w - old.color.w) < 1.f)
                        changed.skyMotion = true;
                    else changed.source = true;
                }
                old = source;
                continue;
            }
            // A point light on a rotating pickup has no angular falloff.
            // Only spotlights use the orientation and cone angles in the trace.
            if (source.color != old.color || source.position.w != old.position.w ||
                (sun ? source.position != old.position : source.direction.w != old.direction.w) ||
                (spot && glm::vec2(source.params) != glm::vec2(old.params)))
                changed.source = true;
            if ((!sun && source.position != old.position) ||
                (spot && glm::vec3(source.direction) != glm::vec3(old.direction)))
                changed.localMotion = true;
            old = source;
        }
        atmosphere = params.atmosphere;
        return changed;
    }
};

// A sweep completes when the ordinary walk has covered both layers.
// With a single layer the same cursor advance is recorded twice.
struct SweepProgress {
    std::uint32_t fixed{}, detail{};

    bool Advance(SweepProgress step, std::uint32_t cells) {
        fixed += step.fixed;
        detail += step.detail;
        if (std::min(fixed, detail) < cells) return false;
        fixed = detail = 0;
        return true;
    }
};

// Count real sweeps, including when unused priority slots return to the
// ordinary walk or the budget changes during a global lighting edit.
struct ResponseWindow {
    std::uint32_t remaining{};
    SweepProgress progress{};

    void Advance(SweepProgress step, std::uint32_t cells) {
        if (remaining && progress.Advance(step, cells)) --remaining;
    }
};

// Read back completed frame slots only. Evaluate full sweeps so a quiet slice
// or a high near-grid budget cannot mask changes in the other layer.
struct Convergence {
    DdgiSettings inputs{};
    std::uint64_t epoch{};
    struct Layer {
        double sum{};
        std::uint32_t active{};
        float Mean() const { return active ? float(sum / active) : 0.f; }
    } layers[2];
    SweepProgress progress;
    std::uint32_t sweeps{}, stable{};
    float drift{};
    float retained{1.f};
    bool sleeping{};

    void Observe(const Readback& data, std::uint32_t count, std::uint32_t fixed,
                 SweepProgress step, std::uint32_t cells) {
        for (std::uint32_t i = 0; i < count; ++i) {
            const float delta = data.drift[i];
            if (delta < 0.f) continue; // inactive probe
            auto& layer = layers[i >= fixed];
            layer.sum += std::isfinite(delta) ? delta : 1.f;
            ++layer.active;
        }
        // Count the ordinary cursor advances of the retired submission.
        // Repeated visits to a busy cell must never complete a sweep.
        if (!progress.Advance(step, cells)) return;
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

    void CheckInputs(DdgiSettings next, bool dirty) {
        // Receiver-only controls do not change any cached lighting.
        next.showProbes = next.showInactive = next.showLocalUpdates = next.indirectOnly = false;
        if (next.schedule == DdgiSchedule::RoundRobin) next.localBudget = next.localRadius = 0.f;
        if (!next.skinnedOcclusion) next.skinnedBounce = false;
        if (!next.skinnedOcclusion)
            next.skinnedRadius = next.skinnedResponse = 0.f;
        next.skyOnly = next.skyOcclusion = false;
        next.unifiedView = GiDebugView::Off;
        next.skyIntensity = 1.f; // Applied only at the receiver.
        next.intensity = 1.f;
        next.viewBias = 0.f;
        if (!next.nearField) next.nearScale = next.nearBudget = 0.f;
        if (!dirty && inputs == next) return;
        ++epoch;
        inputs = next;
        progress = {};
        sweeps = stable = 0;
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
    std::uint64_t rigidRevision{};
    NearGrid detail;
    std::unique_ptr<LocalSchedule> local, cyclicTags;
    ddgi::SkinHistory skins;
    LightingState lighting;
    ResponseWindow lightResponse, geometryResponse, relight, skyMotion, skyRefresh, cachePulse;
    Convergence convergence;
    Counters lastStats{};
    VkImageView skybox{}, irradiance{};
    AtmosphereData skySnapshot{};
    bool skyEnabled{}, cutouts{};
    float skyDistance{}, skyContribution{}, skyClamp{};
};

// Ping-pong storage for temporal reservoirs, receiving surfaces and resolved
// radiance. The two dispatches share the graphics queue with the atlas. Keep
// old allocations in the flight slots until the last referencing fence retires.
struct DiStorage {
    lut::Buffer buffer;
    VkDeviceAddress address{};
    VkDeviceSize bytes{};
};

struct DirectLighting {
    std::shared_ptr<DiStorage> storage;
    glm::vec3 eye{}, direction{};
    glm::uvec3 shape{}, controls{};
    glm::vec4 tuning{};
    float radius{};
    bool recorded{};
    std::uint32_t sequence{};

    void Prepare(const lut::VulkanWindow& window, const lut::Allocator& allocator, lut::PipelineLayout& layout,
        lut::Pipeline& pipeline, const DdgiSettings& settings, const glsl::SceneUniform& scene, VkExtent2D extent,
        const Composite& previous, const glm::mat4& previousVP, std::uint32_t step, bool reset,
        Parameters& params, DdgiStatus& status, bool adaptive, bool enhanced, bool stable) {
        const auto width = (extent.width + step - 1) / step;
        const auto height = (extent.height + step - 1) / step;
        // Three uvec4 planes per history. Address the extra allocation through
        // BDA to preserve DDGI's six-storage-descriptor device contract.
        // V2 adds one current-frame plane of independent estimates shared
        // between dispatches. It is never used as a history surface.
        const VkDeviceSize bytes = VkDeviceSize(width) * height * (settings.restirV2 ? 7 : 6) * 16;
        if (!bytes || bytes > (64u << 20)) throw lut::Error("ReSTIR DI receiver budget exceeded");
        if (!pipeline.handle)
            pipeline = Compute(window.device, layout.handle, settings.restirV2 ?
                "Assets/Shaders/spirv/ddgi_restir_v2.comp.spv" : "Assets/Shaders/spirv/ddgi_restir.comp.spv", adaptive, enhanced, stable);
        if (!storage || storage->bytes != bytes) {
            auto next = std::make_shared<DiStorage>();
            next->buffer = lut::create_buffer(allocator, bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
            VkBufferDeviceAddressInfo address{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
            address.buffer = next->buffer.buffer;
            next->address = vkGetBufferDeviceAddress(window.device, &address);
            if (!next->address) throw lut::Error("ReSTIR DI buffer has no device address");
            next->address += next->buffer.offset;
            next->bytes = bytes;
            storage = std::move(next);
            reset = true;
        }
        const glm::uvec3 size{extent.width, extent.height, step};
        const glm::uvec3 options{std::clamp(settings.restirCandidates, 1, 32),
            std::clamp(settings.restirHistory, 0, 32), std::clamp(settings.restirNeighbors, 0, 4)};
        const float scale = std::isfinite(settings.restirRadius) ? std::clamp(settings.restirRadius, 1.f, 8.f) : 2.f;
        const glm::vec3 forward{scene.camera[0].z, scene.camera[1].z, scene.camera[2].z};
        const auto unit = [](float x) { return std::isfinite(x) ? std::clamp(x, 0.f, 1.f) : 1.f; };
        params.diTuning = settings.restirV2 ? glm::vec4(
            std::clamp(settings.restirMinCandidates, 1, int(options.x)), settings.restirAdaptive ? 1.f : 0.f,
            unit(settings.restirCorrection), unit(settings.restirRecovery)) : glm::vec4(0.f);
        const bool valid = recorded && !reset && shape == size && controls == options && radius == scale &&
            tuning == params.diTuning &&
            glm::distance(eye, glm::vec3(scene.cameraPos)) < 3.f && glm::dot(direction, forward) > .85f;
        if (!valid) sequence = 0;
        params.diPreviousVP = previousVP;
        const auto& inv = previous.inverseVP;
        params.diRows = {inv[3].y - eye.y * inv[3].w, inv[1].y - eye.y * inv[1].w, scale, 0.f};
        params.diBuffer = storage->address;
        params.diCells = width * height;
        params.diHistory = valid && options.y != 0;
        params.diOptions = glm::uvec4(options, sequence++);
        status.restirActive = true;
        status.restirHistoryValid = params.diHistory != 0;
        status.restirBytes = bytes;
        eye = glm::vec3(scene.cameraPos);
        direction = forward;
        shape = size;
        controls = options;
        tuning = params.diTuning;
        radius = scale;
        recorded = false;
    }
};

struct Frame {
    std::shared_ptr<DiStorage> di;
    std::shared_ptr<lut::Buffer> receiver;
    VkPipeline diPipeline{};
    VkDescriptorSet set{};
    lut::Buffer parameters, counters;
    std::uint64_t statsEpoch{};
    std::uint64_t driftEpoch{};
    std::uint32_t measured{};
    std::uint64_t scrollEpoch{};
    std::vector<std::uint16_t> cacheSlots;
    SweepProgress walk;
    std::shared_ptr<Volume> volume;
    std::shared_ptr<Materials> materials;
};

struct Pipelines {
    lut::DescriptorSetLayout bindings;
    lut::PipelineLayout layout;
    lut::Pipeline scroll, placement, trace, integrate, filter, emitters, restir, restirV2, restirAdaptive, restirEnhanced, restirStable, composite, markers;
    lut::Sampler sampler;
    lut::DescriptorPool pool;
    VkDeviceSize maxStorage{};
    std::vector<Frame> frames;

    Pipelines(const lut::VulkanWindow& window, const lut::Allocator& allocator, std::size_t frameCount, bool direct = false);
    void EnsureComposite(const lut::VulkanWindow&);
    void Bind(VkDevice, const Frame&, const RayQueryScene::Inputs&, const DdgiRenderer::Inputs&) const;
};

Pipelines::Pipelines(const lut::VulkanWindow& window, const lut::Allocator& allocator, std::size_t frameCount, bool direct) {
    const auto device = window.device;
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(window.physicalDevice, &props);
    maxStorage = props.limits.maxStorageBufferRange;
    if (props.limits.maxPerStageDescriptorStorageBuffers < 6)
        throw lut::Error("DDGI requires six compute storage buffers");

    constexpr auto cs = VK_SHADER_STAGE_COMPUTE_BIT;
    constexpr auto fs = VK_SHADER_STAGE_FRAGMENT_BIT;
    std::array<VkDescriptorSetLayoutBinding, 18> entries{};
    entries[0] = {0, kAs, 1, cs};
    for (std::uint32_t i = 1; i <= 5; ++i)
        entries[i] = {i, kStorage, 1, VkShaderStageFlags(i == 2 || i == 3 ? cs | fs : cs)};
    entries[6] = {6, kUniform, 1, cs | kGraphics};
    entries[7] = {7, kTexture, 1, cs | fs};
    for (std::uint32_t i = 8; i < 16; ++i)
        entries[i] = {i, kTexture, 1, VkShaderStageFlags(i <= 10 || i == 15 ? cs | fs : fs)};
    entries[16] = {17, kStorage, 1, cs | kGraphics};
    entries[17] = {18, kTexture, 1, cs};
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = static_cast<std::uint32_t>(entries.size());
    setInfo.pBindings = entries.data();
    VkDescriptorSetLayout setLayout{};
    Check(vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &setLayout), "bindings");
    bindings = lut::DescriptorSetLayout(device, setLayout);

    const VkPushConstantRange range{kPushStages, 0, sizeof(Composite)};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &setLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &range;
    VkPipelineLayout rawLayout{};
    Check(vkCreatePipelineLayout(device, &layoutInfo, nullptr, &rawLayout), "pipeline layout");
    layout = lut::PipelineLayout(device, rawLayout);
    if (direct) {
        emitters = Compute(device, rawLayout, "Assets/Shaders/spirv/ddgi_emitters.comp.spv");
        VkPipelineColorBlendAttachmentState add{};
        add.blendEnable = VK_TRUE;
        add.srcColorBlendFactor = add.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        add.colorBlendOp = VK_BLEND_OP_ADD;
        composite = CreateFullscreenEffectPipeline(window, rawLayout, "Assets/Shaders/spirv/ddgi_composite.frag.spv",
            VK_FORMAT_R16G16B16A16_SFLOAT, 7, 1, VK_FORMAT_UNDEFINED, &add);
    } else {
        scroll = Compute(device, rawLayout, "Assets/Shaders/spirv/ddgi_scroll.comp.spv");
        placement = Compute(device, rawLayout, "Assets/Shaders/spirv/ddgi_placement.comp.spv");
        trace = Compute(device, rawLayout, "Assets/Shaders/spirv/ddgi_trace.comp.spv");
        integrate = Compute(device, rawLayout, "Assets/Shaders/spirv/ddgi_integrate.comp.spv");
        filter = Compute(device, rawLayout, "Assets/Shaders/spirv/ddgi_filter.comp.spv");
    }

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
        if (!direct) frame.counters = lut::create_buffer(allocator, sizeof(Readback), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT);
    }
}

// An RTGI-only session has no screen emitter pass, full-screen DDGI
// composite or probe markers. Defer their creation until DDGI owns the view.
void Pipelines::EnsureComposite(const lut::VulkanWindow& window) {
    if (!emitters.handle)
        emitters = Compute(window.device, layout.handle, "Assets/Shaders/spirv/ddgi_emitters.comp.spv");
    if (!composite.handle)
        composite = CreateFullscreenEffectPipeline(window, layout.handle, "Assets/Shaders/spirv/ddgi_composite.frag.spv",
            VK_FORMAT_R16G16B16A16_SFLOAT);
    if (!markers.handle)
        markers = CreateFullscreenEffectPipeline(window, layout.handle, "Assets/Shaders/spirv/ddgi_probes.frag.spv",
            VK_FORMAT_R16G16B16A16_SFLOAT, 7, 1, VK_FORMAT_UNDEFINED, nullptr, VK_FORMAT_UNDEFINED,
            "Assets/Shaders/spirv/ddgi_probes.vert.spv");
}

void Pipelines::Bind(VkDevice device, const Frame& frame, const RayQueryScene::Inputs& rays,
    const DdgiRenderer::Inputs& inputs) const {
    VkWriteDescriptorSetAccelerationStructureKHR top{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    top.accelerationStructureCount = 1;
    top.pAccelerationStructures = &rays.world;
    std::array<VkWriteDescriptorSet, 18> writes{};
    for (std::uint32_t i = 0; i < writes.size(); ++i) {
        writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        writes[i].dstSet = frame.set;
        writes[i].dstBinding = i;
        writes[i].descriptorCount = 1;
    }
    writes[0].descriptorType = kAs;
    writes[0].pNext = &top;
    // Direct light has no atlas. Its unused probe slots alias receiver scratch.
    const auto scratch = frame.receiver ? frame.receiver->buffer : frame.volume->rays.buffer;
    const auto shared = inputs.emitters;
    // Without indexed emitters the direct kernel only uses the uniform lights.
    // Bind a valid, read-only SSBO in the two unused material slots.
    const bool lightsOnly = frame.receiver && !frame.materials->emitterCount;
    const VkDescriptorBufferInfo buffers[]{
        {rays.meshes, 0, VK_WHOLE_SIZE}, {scratch, 0, VK_WHOLE_SIZE},
        {frame.receiver ? scratch : frame.volume->probes.buffer, 0, VK_WHOLE_SIZE},
        {lightsOnly ? rays.meshes : shared ? shared.materials : inputs.CacheOnly() ? inputs.hitMaterials : frame.materials->entries.gpu.buffer, 0, VK_WHOLE_SIZE},
        {lightsOnly ? rays.meshes : shared ? shared.texels : inputs.CacheOnly() ? inputs.hitTexels : frame.materials->texels->buffer, 0, VK_WHOLE_SIZE},
        {frame.parameters.buffer, 0, sizeof(Parameters)}
    };
    for (std::size_t i = 0; i < std::size(buffers); ++i) {
        writes[i+1].descriptorType = i == 5 ? kUniform : kStorage;
        writes[i+1].pBufferInfo = &buffers[i];
    }
    const auto views = Images(inputs);
    VkDescriptorImageInfo images[9]{};
    images[0] = {inputs.environmentSampler, inputs.irradiance, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    for (std::size_t i = 0; i < views.size(); ++i)
        images[i+1] = {sampler.handle, views[i].view, i == 0
            ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    for (std::size_t i = 0; i < std::size(images); ++i) {
        writes[i+7].descriptorType = kTexture;
        writes[i+7].pImageInfo = &images[i];
    }
    const VkDescriptorBufferInfo placementBuffer{frame.receiver ? scratch : frame.volume->placements.buffer, 0, VK_WHOLE_SIZE};
    writes[16].dstBinding = 17;
    writes[16].descriptorType = kStorage;
    writes[16].pBufferInfo = &placementBuffer;
    const VkDescriptorImageInfo sky{inputs.environmentSampler, inputs.skybox, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    writes[17].dstBinding = 18;
    writes[17].descriptorType = kTexture;
    writes[17].pImageInfo = &sky;
    vkUpdateDescriptorSets(device, static_cast<std::uint32_t>(writes.size()), writes.data(), 0, nullptr);
}
} // namespace

struct DdgiRenderer::Impl {
    std::unique_ptr<Pipelines> pipelines;
    std::shared_ptr<Materials> materials;
    MaterialEntries spare;
    std::shared_ptr<Volume> volume;
    std::string failure;
    DdgiSettings failedSettings{};
    Inputs inputs{};
    VkExtent2D extent{};
    Composite composite{};
    DirectLighting di;
    VkExtent2D diFailedSize{};
    std::string diFailure;
    bool diFailedV2{}, diFailedAdaptive{}, diFailedEnhanced{}, diFailedStable{};
    glm::mat4 viewProjection{};
    glm::vec4 feedback{};
    std::uint64_t statsEpoch{};
    bool showProbes{}, showInactive{}, showLocalUpdates{};
    std::size_t slot{};
    std::uint32_t updateCount{}, resetSequence{};
    bool autoBounds{}, adaptLargeScenes{};
    bool clear{}, scroll{}, unifiedLighting{};
};

DdgiRenderer::DdgiRenderer() = default;
DdgiRenderer::~DdgiRenderer() = default;
void DdgiRenderer::Shutdown() { mImpl.reset(); }

void DdgiRenderer::Invalidate() {
    if (!mImpl) return;
    mImpl->di = {};
    mImpl->diFailure.clear();
    mImpl->materials.reset();
    mImpl->spare = {};
    mImpl->volume.reset();
    mImpl->failure.clear();
}

static void PrepareSampler(auto& state, const lut::VulkanWindow& window, const lut::Allocator& allocator,
    const DdgiSettings& settings, const glsl::SceneUniform& scene, VkExtent2D extent, std::uint32_t step,
    bool resolveEmitters, bool changedIndex, Parameters& params, DdgiStatus& status, bool adaptive = false, bool enhanced = false, bool stable = false) {
    auto& pipelines = *state.pipelines;
    auto& frame = pipelines.frames.at(state.slot);
    if (!settings.restirDi || !resolveEmitters) {
        state.di = {};
        state.diFailure.clear();
    } else {
        if (state.clear || state.diFailedV2 != settings.restirV2 || state.diFailedAdaptive != adaptive ||
            state.diFailedEnhanced != enhanced || state.diFailedStable != stable ||
            state.diFailedSize.width != extent.width || state.diFailedSize.height != extent.height)
            state.diFailure.clear();
        if (state.diFailure.empty()) {
            try {
                auto& pipeline = stable ? pipelines.restirStable : enhanced ? pipelines.restirEnhanced :
                    adaptive ? pipelines.restirAdaptive :
                    settings.restirV2 ? pipelines.restirV2 : pipelines.restir;
                state.di.Prepare(window, allocator, pipelines.layout, pipeline, settings, scene, extent,
                    state.composite, state.viewProjection, step, state.clear || changedIndex, params, status, adaptive, enhanced, stable);
                frame.diPipeline = pipeline.handle;
                frame.di = state.di.storage;
            } catch (const std::exception& error) {
                // Keep the ordinary explicit sampler and avoid retrying
                // a failed optional allocation every frame.
                state.di = {};
                state.diFailedV2 = settings.restirV2;
                state.diFailedAdaptive = adaptive;
                state.diFailedEnhanced = enhanced;
                state.diFailedStable = stable;
                state.diFailedSize = extent;
                state.diFailure = error.what();
            }
        }
        if (!state.diFailure.empty()) {
            status.restirFallback = true;
            status.message = state.diFailure;
        }
    }
}

bool DdgiRenderer::Prepare(const lut::VulkanWindow& window, const lut::Allocator& allocator,
    std::size_t slot, std::size_t frameCount, const RayQueryScene* rayScene, const RayQueryStatistics& rayStats,
    const DdgiSettings& requested, std::uint32_t resetSequence, const glsl::SceneUniform& scene,
    VkExtent2D extent, const Inputs& inputs, std::span<const RayQueryGeometry> geometry,
    const EngineModel& model, std::span<const DdgiTexture> textures, DdgiStatus& status) {
    status = {};
    auto settings = requested;
    const bool local = settings.schedule == DdgiSchedule::LocalPriority;
    settings.localBudget = std::isfinite(settings.localBudget)
        ? std::clamp(settings.localBudget, DdgiSettings::kMinLocalBudget, DdgiSettings::kMaxLocalBudget)
        : DdgiSettings{}.localBudget;
    settings.localRadius = std::isfinite(settings.localRadius)
        ? std::clamp(settings.localRadius, DdgiSettings::kMinLocalRadius, DdgiSettings::kMaxLocalRadius)
        : DdgiSettings{}.localRadius;
    settings.skinnedRadius = std::isfinite(settings.skinnedRadius)
        ? std::clamp(settings.skinnedRadius, DdgiSettings::kMinSkinRadius, DdgiSettings::kMaxSkinRadius)
        : DdgiSettings{}.skinnedRadius;
    settings.skinnedResponse = std::isfinite(settings.skinnedResponse)
        ? std::clamp(settings.skinnedResponse, 0.f, 1.f) : DdgiSettings{}.skinnedResponse;
    // RenderSystem has waited for this frame's fence. Older submissions retain
    // their own bindings, volume and material tables across edits and resizes.
    if (mImpl && mImpl->pipelines) {
        auto& retired = mImpl->pipelines->frames[slot];
        retired.di.reset();
        retired.volume.reset();
        // Only recycle after the final referencing frame has signaled. The
        // active table has a separate reference in Impl and is never mutated.
        if (mImpl->materials && retired.materials.use_count() == 1)
            mImpl->spare = std::move(retired.materials->entries);
        retired.materials.reset();
    }
    if (!rayScene || rayScene->LightingInputs().batches.empty()) {
        Invalidate();
        if (settings.enabled) status.message = rayScene ? "DDGI requires rigid geometry." : rayStats.message;
        return false;
    }
    if (!mImpl) mImpl = std::make_unique<Impl>();
    auto& state = *mImpl;
    const bool cache = inputs.CacheOnly();
    const bool borrowed = cache || inputs.emitters;
    const bool changeOwner = cache != state.inputs.CacheOnly() || bool(inputs.emitters) != bool(state.inputs.emitters);
    // A reduced cache budget can fit after an allocation failure. Keep
    // latching failures while the requested resource sizes are unchanged.
    const bool retryCache = cache && (settings.probesPerFrame != state.failedSettings.probesPerFrame ||
        settings.raysPerProbe != state.failedSettings.raysPerProbe ||
        settings.skyContribution != state.failedSettings.skyContribution);
    // An optional emitter table can exceed the budget. Allow disabling it
    // without requiring an explicit probe reset after a failed allocation.
    const bool retryEmitters = !cache && (settings.emitterPolicy != state.failedSettings.emitterPolicy ||
        settings.restirDi != state.failedSettings.restirDi);
    if (!state.failure.empty() && !retryCache && !retryEmitters && !changeOwner && resetSequence == state.resetSequence) {
        status.message = state.failure;
        return false;
    }
    try {
        state.failure.clear();
        if (!state.pipelines) state.pipelines = std::make_unique<Pipelines>(window, allocator, frameCount);
        auto& pipelines = *state.pipelines;
        if (!cache) pipelines.EnsureComposite(window);
        auto& frame = pipelines.frames.at(slot);
        // Fit, placement revisions, scrolling and emitter positions only
        // follow the rigid prefix. A shadow ray needs no surface data.
        const auto rays = rayScene->LightingInputs();
        const auto poses = settings.skinnedOcclusion ? rayScene->SurfaceInputs() : rays;
        const bool bounce = settings.skinnedOcclusion && settings.skinnedBounce;
        const auto& hits = bounce ? poses : rays;

        // A moving prop at an extremity must not drag the entire cache with it.
        // Refit on scene activation, grid edits or an explicit history reset.
        const bool refit = changeOwner || !state.volume || !settings.autoBounds || !state.autoBounds ||
            state.adaptLargeScenes != settings.adaptLargeScenes ||
            state.resetSequence != resetSequence || (state.volume->grid.counts !=
                glm::uvec3(settings.counts[0], settings.counts[1], settings.counts[2]));
        const auto grid = refit ? Fit(settings, rays.batches, model, cache) : state.volume->grid;
        status.largeScene = grid.large;
        // The explicit sampler is independent of probe placement. RTGI's
        // cache always keeps ordinary hit emission and has no receiver pass.
        const bool indexLights = !borrowed && settings.UsesExplicitEmitters(grid.large);
        const bool changeSampling = !borrowed && state.materials && state.materials->sampleEmitters != indexLights;
        bool changedIndex = false;
        // Dynamic props can move every frame. Only an edited static emitter
        // changes the world-space light index without changing a material.
        const bool materialChange = rays.materialsChanged || rays.rigidCutoutsChanged || changeOwner ||
            (inputs.emitters && inputs.emitters.changed) ||
            (!borrowed && (!state.materials || changeSampling ||
                (indexLights && MovedDdgiEmitter(rays.moved, model))));
        if (borrowed) {
            state.materials.reset();
            state.spare = {};
        } else if (materialChange || hits.materialsChanged || state.materials->entries.records.size() != hits.batches.size()) {
            auto data = BuildDdgiMaterials(hits.batches, geometry, model, textures, indexLights,
                state.materials ? state.materials->cache.get() : nullptr, rays.cutouts != 0);
            // Fall back to ordinary ray hits if the optional index alone
            // would push an otherwise supported material table over the limit.
            if (data.emitterCount && data.texels.size() > pipelines.maxStorage / sizeof(std::uint32_t))
                data = BuildDdgiMaterials(hits.batches, geometry, model, textures);
            auto materials = std::make_shared<Materials>();
            materials->entries = std::move(state.spare);
            materials->entries.Update(allocator, std::move(data.materials), pipelines.maxStorage);
            if (data.reuseTexels) {
                materials->texels = state.materials->texels;
                materials->texelBytes = state.materials->texelBytes;
            } else {
                materials->texels = std::make_shared<lut::Buffer>(Upload(allocator, data.texels, pipelines.maxStorage));
                materials->texelBytes = data.texels.size() * sizeof(std::uint32_t);
            }
            materials->cache = std::move(data.cache);
            materials->bytes = materials->entries.records.size() * sizeof(DdgiMaterial) + materials->texelBytes;
            materials->emitterCount = data.emitterCount;
            changedIndex = !data.reuseEmitters && (data.emitterCount || (state.materials && state.materials->emitterCount));
            materials->sampleEmitters = indexLights;
            state.materials = std::move(materials);
        }
        status.emitterCount = borrowed ? 0 : state.materials->emitterCount;
        status.spacing = {grid.spacing.x, grid.spacing.y, grid.spacing.z};
        settings.nearField = settings.nearField || grid.large;
        if (cache && grid.large) settings.nearScale = grid.cacheScale;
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
        // The emitter resolve runs after integration and counter readback.
        // Reuse the ray scratch instead of a separate image and descriptor.
        // Cap the cost of visibility queries on high resolution viewports.
        // Visibility for small emitters has an independent cost in dense
        // cities. Scale the receiver lattice with the unified probe budget
        // (5 / 4 / 3 px at 720p), preserving the fine band at the horizon.
        const auto rows = settings.unifiedLighting ? std::clamp(budget * 4u / 5u, 144u, 300u) : 300u;
        const auto step = std::clamp((extent.height + rows - 1u) / rows, 2u, settings.unifiedLighting ? 8u : 6u);
        const auto width = (extent.width + step - 1) / step;
        const auto height = (extent.height + step - 1) / step;
        const VkDeviceSize emitterBytes = status.emitterCount ? VkDeviceSize(width) * height * 16 : 0;
        const VkDeviceSize traceBytes = VkDeviceSize(perProbe) * state.updateCount * 32;
        const auto rayBytes = std::max(traceBytes, emitterBytes);
        // Cache hits and feedback can use either layer. Standalone DDGI
        // retains the original near-only layout. See ddgi_common.glsl.
        const VkDeviceSize surveyBytes = VkDeviceSize(cache ? count : grid.large ? layerCount : 0u) * 8;
        const auto placementBytes = sizeof(Counters) + VkDeviceSize(count) * 16 + surveyBytes +
            (skyEnabled ? VkDeviceSize(count) * 64 * 16 + traceBytes / 4 : 0);
        const bool allocate = !state.volume || state.volume->count != count ||
            state.volume->grid.counts != grid.counts || state.volume->rayBytes < rayBytes ||
            state.volume->placementBytes < placementBytes ||
            state.volume->skyEnabled != skyEnabled;
        if (allocate) {
            auto volume = std::make_shared<Volume>();
            volume->count = count;
            volume->probeBytes = VkDeviceSize(count) * 64 * 24; // 3 pairs per octahedral texel
            volume->rayBytes = rayBytes;
            volume->placementBytes = placementBytes;
            volume->skyEnabled = skyEnabled;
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
        state.clear = changeOwner || changeSampling || allocate || volume.grid != grid || resetSequence != state.resetSequence ||
            state.unifiedLighting != settings.unifiedLighting ||
            state.feedback.z != feedback.z || state.feedback.w != feedback.w ||
            (state.feedback.x > 0.f) != (feedback.x > 0.f);
        const bool geometryChange = volume.rigidRevision != rayStats.rigidRevision;
        const bool clearanceChange = settings.relocation && state.feedback.y != feedback.y;
        if (state.clear) {
            volume.valid = volume.cursor = volume.sweep = 0;
            ++state.statsEpoch;
        }
        state.feedback = feedback;
        state.unifiedLighting = settings.unifiedLighting;
        state.showLocalUpdates = settings.ShowLocalUpdates();
        state.showProbes = settings.showProbes || state.showLocalUpdates;
        state.showInactive = settings.showInactive;
        volume.grid = grid;
        state.autoBounds = settings.autoBounds;
        state.adaptLargeScenes = settings.adaptLargeScenes;
        state.resetSequence = resetSequence;
        state.slot = slot;
        state.inputs = inputs;
        state.extent = extent;
        const bool resolveEmitters = status.emitterCount && settings.intensity > 0 && settings.DebugView() < 2;
        state.composite.flags = {settings.DebugView(), 0, resolveEmitters ? step : 0u, width};

        Parameters params{};
        params.cutouts = rays.cutouts;
        const auto traceSpan = grid.large ? grid.sceneMax - grid.sceneMin : grid.spacing * glm::vec3(grid.counts);
        params.origin = glm::vec4(grid.origin, std::max(1.f, glm::length(traceSpan)));
        const auto c = grid.origin + 0.5f * grid.spacing * (glm::vec3(grid.counts) - 1.f);
        const glm::vec3 center(grid.axis.x*c.x - grid.axis.y*c.z, c.y, grid.axis.y*c.x + grid.axis.x*c.z);
        if (skyEnabled && (state.clear || geometryChange)) {
            // A small manual volume may lie entirely under a much larger roof.
            // A miss is sky only after the ray has cleared all rigid bounds.
            // Grow the conservative range for moving props. Refit it from
            // scratch on a new grid or a change to the set of rigid meshes.
            const bool refitRange = state.clear || rays.layoutChanged;
            if (refitRange) volume.skyDistance = params.origin.w;
            for (const auto* batch : refitRange ? rays.batches : rays.moved) {
                const auto& box = batch->bounds;
                if (box.Valid()) volume.skyDistance = std::max(volume.skyDistance,
                    params.origin.w + (glm::distance(center, box.center) + glm::length(box.halfExtent)));
            }
        }
        params.sky = {skyBlend, std::clamp(settings.skyIntensity, 0.f, DdgiSettings::kMaxIntensity),
            skyClamp, volume.skyDistance};
        const float viewBias = std::isfinite(settings.viewBias)
            ? std::clamp(settings.viewBias, 0.f, DdgiSettings::kMaxViewBias) : 0.f;
        params.eye = glm::vec4(glm::vec3(scene.cameraPos), viewBias);
        params.atmosphere = scene.atmosphere;
        params.spacing = glm::vec4(grid.spacing, std::clamp(settings.radianceClamp, 0.1f, 100.f));
        params.counts = glm::uvec4(grid.counts, perProbe);
        const auto lights = std::min(scene.lightCount, 16u);
        params.work = {volume.cursor, volume.stride, volume.sweep, lights};
        params.settings = {std::clamp(settings.hysteresis, 0.f, 0.99f), std::clamp(settings.normalBias, 0.f, 0.5f),
            std::clamp(settings.visibilityPower, 1.f, 6.f), std::clamp(settings.intensity, 0.f, 8.f)};
        params.environment = scene.environment;
        // A single diffuse gain after sky transport, including the uncovered
        // fallback. Do not change the camera sky, direct lights or specular IBL.
        if (settings.unifiedLighting) {
            params.environment.scalesRotation.y = params.sky.y;
            params.sky.y = 1.f;
        }
        params.basis = glm::vec4(grid.axis, settings.autoBounds ? 0.8f : 0.5f, grid.large ? kLocalSpacing : 0.f);
        params.feedback = feedback;
        params.revision = {volume.placementRevision, 0, fixedUpdates, layerCount};
        if (settings.nearField) {
            const auto scale = std::clamp(settings.nearScale, DdgiSettings::kMinNearScale, DdgiSettings::kMaxNearScale);
            const auto focus = grid.large ? inputs.nearFocus : glm::vec3(scene.cameraPos);
            volume.detail.Locate(params, grid, focus, scale, volume.stride, state.clear, status, rays.batches);
        }
        state.scroll = status.scrolled != 0;
        const auto scheduleStart = std::chrono::steady_clock::now();
        const bool changedMode = bool(volume.local) != local;
        bool globalGeometry = geometryChange || rays.rigidCutoutsChanged;
        if (local) {
            if (!volume.local) volume.local = std::make_unique<LocalSchedule>();
            auto& scheduler = *volume.local;
            const bool start = changedMode || state.clear;
            if (start) scheduler.Start(layerCount, volume.stride, volume.cursor, volume.sweep);
            else if (state.scroll) scheduler.nearLayer.Scroll(volume.detail.samples);
            if (cache && start) {
                scheduler.fixedPriority.Reset(layerCount);
                scheduler.nearPriority.Reset(settings.nearField ? layerCount : 0u);
            } else if (cache && state.scroll) {
                scheduler.nearPriority.Scroll(volume.detail.samples);
                ++scheduler.scrollEpoch;
            }

            // Any missed delta invalidates the endpoint cache. For a valid
            // delta, postpone the wider placement survey until the slot is
            // actually visited, independently of its lighting priority.
            if (!start && !rays.rigidCutoutsChanged && geometryChange && volume.rigidRevision + 1 == rayStats.rigidRevision)
                globalGeometry = !scheduler.Track(rays, grid, params, status, settings.localRadius);
            if (start || globalGeometry)
                scheduler.Snapshot(rays, layerCount, settings.nearField);
        } else if (changedMode) {
            // Recheck pending placements when returning to the cyclic path.
            volume.local.reset();
            globalGeometry = true;
        }
        // Independent limit for pose endpoint visits. Large or malformed
        // skins can defer to the regular walk without dirtying placement.
        std::uint32_t poseVisits = 16384;
        if (local || state.clear || !settings.fastResponse) volume.cyclicTags.reset();
        else if (state.scroll && volume.cyclicTags)
            volume.cyclicTags->nearLayer.Scroll(volume.detail.samples);
        const bool opacityChanged = volume.cutouts != bool(rays.cutouts);
        volume.cutouts = rays.cutouts != 0;
        volume.skins.Track(poses, geometry, model, bounce, state.clear || changedMode, opacityChanged,
            [&](const RenderBounds& box, bool surface) {
                if (state.clear || status.skinnedFallback || (!local && !settings.fastResponse)) return;
                if (!local && !volume.cyclicTags) {
                    volume.cyclicTags = std::make_unique<LocalSchedule>();
                    volume.cyclicTags->fixed.Reset(layerCount, true);
                    volume.cyclicTags->nearLayer.Reset(settings.nearField ? layerCount : 0u, true);
                }
                auto& tags = local ? volume.local : volume.cyclicTags;
                status.skinnedFallback = !tags->Mark(box, grid, params, status,
                    settings.skinnedRadius, poseVisits, true, surface);
            }, status);
        if (status.skinnedDraws) {
            // Custom indices form a 24-bit rigid prefix and animated suffix.
            // An admitted pose guarantees room for the boundary in 24 bits.
            params.skinMask = (static_cast<std::uint32_t>(rays.batches.size()) << 8) |
                (rays.cutouts ? 0x28u : 0x08u) | (bounce ? 0x02u : 0u);
            if (skyEnabled && bounce)
                params.sky.w = std::max(params.sky.w, params.origin.w + volume.skins.Reach(center));
        }
        params.skinResponse = settings.skinnedResponse;
        status.fullPlacement = state.clear || globalGeometry || clearanceChange;
        if (status.fullPlacement) volume.placementRevision = 1u + volume.placementRevision % 0x7fffffffu;
        volume.rigidRevision = rayStats.rigidRevision;
        params.revision.x = volume.placementRevision;
        const auto trackTime = std::chrono::steady_clock::now() - scheduleStart;
        if (!scene.iblEnabled) params.environment.scalesRotation.x = 0.f;
        std::copy_n(scene.lights, lights, params.lights);
        // HDRI replacements and discontinuous procedural edits visit each layer
        // once without mixing the previous sky into new samples.
        // Retain visibility and keep displaying unvisited cells during the sweep.
        const bool replaced = volume.skybox && (volume.skybox != inputs.skybox || volume.irradiance != inputs.irradiance);
        const bool skyCut = replaced && !ContinuousSky(volume.skySnapshot, inputs.skySnapshot);
        if (state.clear) volume.skyRefresh = {};
        else if (skyCut) volume.skyRefresh = {1};
        if (volume.skyRefresh.remaining) {
            params.revision.y |= 4u;
            status.responding = true;
        }
        const bool skyChange = skyCut || (skyEnabled && (volume.skyClamp != skyClamp ||
            volume.skyContribution != skyBlend));
        volume.skybox = inputs.skybox;
        volume.irradiance = inputs.irradiance;
        volume.skySnapshot = inputs.skySnapshot;
        volume.skyClamp = skyClamp;
        volume.skyContribution = skyBlend;
        if (!cache || !local || state.clear || !settings.fastResponse) volume.cachePulse = {};
        else if (volume.lighting.QueueCacheLights(*volume.local, grid, params, status))
            volume.cachePulse = {3}; // Follow the three rounds of rapid probe relighting.
        const auto lighting = volume.lighting.Update(params, settings.unifiedLighting);
        const bool skyMotion = lighting.skyMotion || (replaced && !skyCut);
        // A moving headlamp still wakes the scheduler. On a city grid it
        // shouldn't restart global history rejection on every frame.
        const bool lightChange = lighting.source || materialChange || skyChange ||
            (!grid.large && lighting.localMotion);
        if (state.clear || !settings.fastResponse) {
            volume.lightResponse = volume.geometryResponse = volume.relight = volume.skyMotion = {};
        } else {
            if (lightChange) volume.lightResponse = {1};
            if (globalGeometry) volume.geometryResponse = {1};
            if (skyMotion) volume.skyMotion = {1};
            if (volume.lightResponse.remaining) params.revision.y |= 1u;
            if (volume.geometryResponse.remaining) params.revision.y |= 2u;
            if (volume.skyMotion.remaining) params.revision.y |= 8u;
            if (!settings.rapidRelight) volume.relight = {};
            else if (lightChange) volume.relight = {3};
            params.shift.w = volume.relight.remaining;
            status.responding = params.revision.y != 0 || params.shift.w != 0;
        }
        auto& convergence = volume.convergence;
        convergence.CheckInputs(settings,
            state.clear || lightChange || lighting.localMotion || geometryChange || status.skinnedChanged || state.scroll);
        // The frame fence has signaled. Changes invalidate stale measurements,
        // including ones queued by earlier submissions of this same volume.
        Readback result;
        if (frame.statsEpoch == state.statsEpoch &&
            vmaCopyAllocationToMemory(allocator.allocator, frame.counters.allocation, 0, &result,
                sizeof(Counters) + frame.measured * sizeof(float)) == VK_SUCCESS) {
            volume.lastStats = result.counters;
            status.retiredRayCount = result.counters.rays;
            status.statsReady = true;
            if (cache) {
                // The task mapping belongs to the retired submission, never
                // to this frame. Discard stale near samples across a scroll.
                for (std::uint32_t i = 0; i < frame.measured; ++i) {
                    const auto sample = ddgi::CachePriority::Decode(result.drift[i]);
                    result.drift[i] = sample.x;
                    if (!local || i >= frame.cacheSlots.size()) continue;
                    auto& scheduler = *volume.local;
                    const auto id = frame.cacheSlots[i];
                    if (id < layerCount) scheduler.fixedPriority.Observe(id, sample);
                    else if (frame.scrollEpoch == scheduler.scrollEpoch)
                        scheduler.nearPriority.Observe(id - layerCount, sample);
                }
            }
            if (frame.measured && frame.driftEpoch == convergence.epoch && !convergence.sleeping)
                convergence.Observe(result, frame.measured, fixedUpdates, frame.walk, layerCount);
        }
        // Preserve full-sweep measurements even during continuous animation.
        // Resuming sleep requires fresh stable sweeps after the last change.
        if (skyMotion) {
            convergence.stable = 0;
            convergence.retained = 1.f;
            convergence.sleeping = false;
        }
        status.driftReady = convergence.sweeps != 0;
        status.drift = convergence.drift;
        status.sleeping = convergence.sleeping;
        status.relocated = volume.lastStats.relocated;
        status.inactive = volume.lastStats.inactive;
        const auto dispatchStart = std::chrono::steady_clock::now();
        frame.walk = {fixedUpdates, settings.nearField ? status.nearUpdated : fixedUpdates};
        if (status.sleeping) {
            state.updateCount = status.nearUpdated = 0;
            status.nearValid = volume.detail.valid;
            status.statsReady = true;
        } else {
            if (local) {
                auto& scheduler = *volume.local;
                // A discontinuous sky replacement needs one complete normal
                // walk. An arriving near slab already preempts the local FIFO.
                const float share = (params.revision.y & 4u) ? 0.f : settings.localBudget;
                const auto write = [&](std::uint32_t slot, std::uint32_t task) {
                    params.workList[slot / 4][slot % 4] = task;
                };
                // Preserve the first two fixed sweeps and sky replacement.
                // Visible cells only compete for a fraction of a warm layer.
                std::span<const std::uint32_t> preferredFixed, preferredNear;
                if (cache && volume.sweep >= 2 && share > 0.f) {
                    const auto view = BuildFrustum(scene.projection * scene.camera);
                    const glm::vec3 eye(scene.cameraPos);
                    preferredFixed = scheduler.fixedPriority.Select(
                        {grid.origin, grid.spacing, grid.counts, {}, grid.axis, grid.large}, view, eye,
                        volume.stride, fixedUpdates, settings.intensity);
                    if (settings.nearField && volume.detail.valid == layerCount)
                        preferredNear = scheduler.nearPriority.Select(
                            {glm::vec3(params.fine), {status.nearSpacing[0], status.nearSpacing[1], status.nearSpacing[2]},
                                grid.counts, glm::uvec3(params.ring), grid.axis, grid.large},
                            view, eye, volume.stride, status.nearUpdated, settings.intensity);
                }
                const auto prior = volume.cursor;
                frame.walk.fixed = scheduler.fixed.Schedule(scheduler.samples, volume.valid, volume.cursor,
                    fixedUpdates, share, 0, [&](auto i) { return (i * volume.stride) % layerCount; }, write, status,
                    grid.large, preferredFixed);
                if (prior + frame.walk.fixed >= layerCount) ++volume.sweep;
                if (settings.nearField) {
                    auto& nearGrid = volume.detail;
                    frame.walk.detail = scheduler.nearLayer.Schedule(nearGrid.samples, nearGrid.valid, nearGrid.cursor,
                        status.nearUpdated, share, layerCount, [&](auto i) { return nearGrid.order[i]; },
                        [&](auto i, auto task) { write(fixedUpdates + i, task); }, status, grid.large, preferredNear);
                    status.nearValid = nearGrid.valid;
                } else frame.walk.detail = frame.walk.fixed;
                status.responding |= status.localUpdated != 0;
            } else {
                if (settings.nearField) volume.detail.Schedule(params, status);
                if (volume.cyclicTags && (volume.cyclicTags->fixed.HasTags() || volume.cyclicTags->nearLayer.HasTags())) {
                    auto& tags = *volume.cyclicTags;
                    for (std::uint32_t i = 0; i < state.updateCount; ++i) {
                        auto& task = params.workList[i/4][i%4];
                        if (i < fixedUpdates)
                            task |= tags.fixed.ConsumeTag(((volume.cursor + i) * volume.stride) % layerCount, status);
                        else task |= tags.nearLayer.ConsumeTag((task & 0xffffu) - layerCount, status);
                    }
                    status.responding |= status.skinnedUpdated != 0;
                    if (status.skinnedUpdated) params.revision.y |= 16u;
                }
                if (volume.cyclicTags && !settings.skinnedOcclusion &&
                    !volume.cyclicTags->fixed.HasTags() && !volume.cyclicTags->nearLayer.HasTags())
                    volume.cyclicTags.reset();
                volume.valid = std::min(layerCount, volume.valid + fixedUpdates);
                volume.cursor += fixedUpdates;
                if (volume.cursor >= layerCount) {
                    volume.cursor -= layerCount;
                    ++volume.sweep;
                }
            }
            for (auto* window : {&volume.skyRefresh, &volume.lightResponse, &volume.geometryResponse,
                                 &volume.skyMotion, &volume.relight, &volume.cachePulse})
                window->Advance(frame.walk, layerCount);
            if (status.statsReady) {
                status.rayCount = volume.lastStats.rays;
                status.placementRays = volume.lastStats.placementRays;
            }
        }
        status.fixedCursor = volume.cursor;
        status.nearCursor = volume.detail.cursor;
        if (local) {
            // A zero stride selects the explicit task list for both layers.
            // Supply actual fixed sweep progress for the sky cross-fade.
            params.work = {volume.cursor, 0, volume.sweep, lights};
            if (settings.fastResponse) params.revision.y |= 16u;
        }
        status.scheduleUs = std::chrono::duration<float, std::micro>(
            trackTime + (std::chrono::steady_clock::now() - dispatchStart)).count();
        frame.statsEpoch = status.sleeping ? 0 : state.statsEpoch;
        frame.driftEpoch = convergence.epoch;
        frame.measured = settings.adaptiveUpdates ? state.updateCount : 0;
        frame.cacheSlots.resize(cache && local ? frame.measured : 0u);
        if (!frame.cacheSlots.empty()) {
            frame.scrollEpoch = volume.local->scrollEpoch;
            for (std::uint32_t i = 0; i < frame.measured; ++i)
                frame.cacheSlots[i] = std::uint16_t(params.workList[i / 4][i % 4] & 0xffffu);
        }
        params.ring.w = frame.measured ? 1 : 0;
        // This material model bit is independent of the temporal change flags.
        if (settings.unifiedLighting) params.revision.y |= 32u;
        // RTGI retains hit emission. Its index is a sampling proposal only.
        if (cache) params.revision.y |= 64u;
        if (status.emitterCount || (!cache && inputs.emitters)) params.revision.y |= 128u;
        PrepareSampler(state, window, allocator, settings, scene, extent, step, resolveEmitters, changedIndex, params, status);
        // Borrowing the independent index disables the integrated screen sampler.
        // The secondary hit can therefore borrow its row constants too.
        if (!cache && inputs.emitters && inputs.emitters.emitterModel.x > 0.f) {
            params.revision.y |= 1024u;
            params.diRows = inputs.emitters.emitterModel;
        }
        Check(vmaCopyMemoryToAllocation(allocator.allocator, &params, frame.parameters.allocation, 0, sizeof(params)),
            "frame upload");
        frame.volume = state.volume;
        frame.materials = state.materials;
        pipelines.Bind(window.device, frame, hits, inputs);
        status.active = true;
        status.probeCount = count;
        status.updated = state.updateCount;
        status.valid = volume.valid + status.nearValid;
        status.bytes = status.restirBytes + volume.rayBytes + volume.probeBytes + volume.placementBytes + (borrowed ? 0 : state.materials->bytes) +
            state.spare.records.size() * sizeof(DdgiMaterial) +
            frameCount * (sizeof(Parameters) + sizeof(Readback));
        return true;
    } catch (const std::exception& error) {
        Invalidate();
        state.resetSequence = resetSequence;
        state.inputs = inputs;
        state.failedSettings = settings;
        state.failure = status.message = error.what();
        return false;
    }
}

bool DdgiRenderer::HistoryReset() const { return mImpl->clear; }
std::uint32_t DdgiRenderer::CacheRelightSweeps() const { return mImpl->volume->cachePulse.remaining; }
float DdgiRenderer::FixedSweepProgress() const {
    const auto& v = *mImpl->volume;
    const auto size = v.grid.counts;
    return float(v.sweep) + float(v.cursor) / float(size.x * size.y * size.z);
}
bool DdgiRenderer::IndirectOnly() const { return mImpl->composite.flags.x != 0; }

std::array<VkDescriptorBufferInfo, 3> DdgiRenderer::ReflectionProbes() const {
    const auto& frame = mImpl->pipelines->frames[mImpl->slot];
    return {{{frame.volume->probes.buffer, 0, VK_WHOLE_SIZE},
             {frame.parameters.buffer, 0, sizeof(Parameters)},
             {frame.volume->placements.buffer, 0, VK_WHOLE_SIZE}}};
}

static void SetReceiverCamera(auto& state, const glm::mat4& viewProjection) {
    // Reconstruct the same point with or without emitter resolve. At city
    // coordinates, subtracting two large terms in FP32 can move a receiver
    // behind its own wall as the camera jitters. Use z - 1 in both shaders.
    auto inverse = glm::inverse(glm::dmat4(viewProjection));
    inverse[3] += inverse[2];
    state.composite.inverseVP = glm::mat4(inverse);
    state.viewProjection = viewProjection;
}

void DdgiRenderer::RecordProbes(VkCommandBuffer cmd, const glm::mat4& viewProjection, FrameGraph* frameGraph) {
    auto& state = *mImpl;
    const auto& pipes = *state.pipelines;
    const auto& frame = pipes.frames[state.slot];
    SetReceiverCamera(state, viewProjection);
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

// Leaves dynamic rendering open for the integrated path's optional probe markers.
static void BeginReceiverComposite(auto& state, VkCommandBuffer cmd, const ImageAndView& output,
    bool backdrop, FrameGraph* frameGraph, bool direct, bool only, bool dispatch = true, bool source = false) {
    const auto& pipes = *state.pipelines;
    const auto& frame = pipes.frames[state.slot];
    FrameGraphCapture graph(frameGraph);
    if (direct) state.composite.flags.x = source ? 1u : 0u; // SSGI bounce source is diffuse only.
    state.composite.flags.y = backdrop ? 1u : 0u;
    vkCmdPushConstants(cmd, pipes.layout.handle, kPushStages, 0, sizeof(Composite), &state.composite);
    if (const auto step = state.composite.flags.z; dispatch && step) {
        // Resolve every frame, even when a converged probe atlas is sleeping.
        const VkExtent2D size{state.composite.flags.w, (state.extent.height + step - 1) / step};
        graph.Pass(direct ? "Static emitters" : "DDGI emitters", direct ? "Direct lighting" : "DDGI");
        graph.Viewport(size);
        graph.Use(state.inputs.depth.image, FrameGraph::Access::Sample);
        graph.Use(state.inputs.normal.image, FrameGraph::Access::Sample);
        if (direct && frame.di) {
            graph.Use(state.inputs.material.image, FrameGraph::Access::Sample);
            graph.Use(state.inputs.mask.image, FrameGraph::Access::Sample);
        }
        Barrier(cmd, kCompute | kFragment | kCopy | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
            VK_ACCESS_2_MEMORY_WRITE_BIT, kCompute, kRead | kWrite | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
            frame.di ? frame.diPipeline : pipes.emitters.handle);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipes.layout.handle, 0, 1, &frame.set, 0, nullptr);
        if (frame.di) {
            auto pass = state.composite;
            pass.flags.y = 2u; // Fresh candidates + temporal resampling.
            vkCmdPushConstants(cmd, pipes.layout.handle, kPushStages, 0, sizeof(pass), &pass);
            vkCmdDispatch(cmd, (size.width + 7) / 8, (size.height + 7) / 8, 1);
            Barrier(cmd, kCompute, kWrite, kCompute, kRead | kWrite);
            // Spatial reuse reads only the immutable temporal reservoirs.
            vkCmdPushConstants(cmd, pipes.layout.handle, kPushStages, 0, sizeof(Composite), &state.composite);
            state.di.recorded = true;
        }
        vkCmdDispatch(cmd, (size.width + 7) / 8, (size.height + 7) / 8, 1);
        Barrier(cmd, kCompute, kWrite, kFragment, kRead);
    }
    if (direct) {
        Barrier(cmd, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    }
    graph.Pass(source ? "Static emitter bounce source" : direct ? "Static emitter composite" : "DDGI composite",
        direct ? "Direct lighting" : "DDGI");
    graph.Viewport(state.extent);
    for (const auto& input : Images(state.inputs)) graph.Use(input.image, FrameGraph::Access::Sample);
    graph.Use(output.image, direct && !only ? FrameGraph::Access::LoadColor : FrameGraph::Access::Color);
    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageView = output.view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = !direct ? VK_ATTACHMENT_LOAD_OP_DONT_CARE :
        only ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    color.clearValue.color.float32[3] = 1.f;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo pass{VK_STRUCTURE_TYPE_RENDERING_INFO};
    pass.renderArea.extent = state.extent;
    pass.layerCount = 1;
    pass.colorAttachmentCount = 1;
    pass.pColorAttachments = &color;
    vkCmdBeginRendering(cmd, &pass);
    const VkViewport viewport{0, 0, float(state.extent.width), float(state.extent.height), 0, 1};
    if (direct && !state.composite.flags.z) return; // Empty isolated view.
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &pass.renderArea);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipes.composite.handle);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipes.layout.handle, 0, 1, &frame.set, 0, nullptr);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

void DdgiRenderer::RecordComposite(VkCommandBuffer cmd, const ImageAndView& output, bool backdrop, FrameGraph* frameGraph) {
    auto& state = *mImpl;
    const auto& pipes = *state.pipelines;
    BeginReceiverComposite(state, cmd, output, backdrop, frameGraph, false, false);
    if (state.showProbes && (!state.showLocalUpdates || state.updateCount)) {
        const Composite markers{state.viewProjection, {state.showInactive ? 1u : 0u, state.showLocalUpdates ? 1u : 0u,
            state.extent.width, state.extent.height}};
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipes.markers.handle);
        vkCmdPushConstants(cmd, pipes.layout.handle, kPushStages, 0, sizeof(markers), &markers);
        vkCmdDraw(cmd, 6, state.showLocalUpdates ? state.updateCount : state.volume->count, 0, 0);
    }
    vkCmdEndRendering(cmd);
}

struct StaticEmitterRenderer::Impl {
    std::unique_ptr<Pipelines> pipelines;
    std::shared_ptr<Materials> materials;
    MaterialEntries spare;
    std::unordered_set<std::uint64_t> sources;
    std::shared_ptr<lut::Buffer> receiver;
    VkDeviceSize capacity{};
    DdgiRenderer::Inputs inputs{};
    DirectLighting di;
    Composite composite{};
    glm::mat4 viewProjection{};
    VkExtent2D extent{}, diFailedSize{};
    std::string diFailure;
    std::size_t slot{};
    std::uint32_t reset{};
    bool diFailedV2{}, diFailedAdaptive{}, diFailedEnhanced{}, diFailedStable{}, clear{}, maps{}, only{}, changed{}, recorded{};
    std::array<GpuLight, MAX_LIGHTS> previousLocals{};
    std::uint32_t sampledMask{}, localMask{}, localQuality{}, localPenumbra{};
    glm::uvec4 fallbackRevision{};
    float localDistance{};
    float localShare{}, staticGain{};
    glm::vec4 adaptiveControls{}, emitterModel{};
    glm::vec4 gloss{};
    bool stable{};
    float rangeCeiling{};
};

StaticEmitterRenderer::StaticEmitterRenderer() = default;
StaticEmitterRenderer::~StaticEmitterRenderer() = default;
void StaticEmitterRenderer::Shutdown() { mImpl.reset(); }
void StaticEmitterRenderer::Invalidate() {
    if (!mImpl) return;
    auto& state = *mImpl;
    state.materials.reset();
    state.sampledMask = 0;
    state.sources.clear();
    state.spare = {};
    state.receiver.reset();
    state.capacity = 0;
    state.di = {};
    state.diFailure.clear();
}

bool StaticEmitterRenderer::Indexed(std::uint64_t entityId) const {
    return mImpl && mImpl->sources.contains(entityId);
}

EmitterTable StaticEmitterRenderer::Table() const {
    if (!mImpl || !mImpl->materials || !mImpl->materials->emitterCount) return {};
    const auto& table = *mImpl->materials;
    return {table.entries.gpu.buffer, table.texels->buffer, mImpl->changed, mImpl->emitterModel};
}

bool StaticEmitterRenderer::Enabled() const { return mImpl && mImpl->composite.flags.z != 0; }

std::uint32_t StaticEmitterRenderer::SampledDiffuseMask() const { return mImpl ? mImpl->sampledMask : 0u; }

bool StaticEmitterRenderer::Only() const { return mImpl && mImpl->only; }

bool StaticEmitterRenderer::Prepare(const lut::VulkanWindow& window, const lut::Allocator& allocator,
    std::size_t slot, std::size_t frames, const RayQueryScene* scene, const RenderSettings& render,
    std::uint32_t localShadowMask, bool includeMaps, std::uint32_t reset, const glsl::SceneUniform& camera,
    VkExtent2D extent, const DdgiRenderer::Inputs& inputs, std::span<const RayQueryGeometry> geometry,
    const EngineModel& model, std::span<const DdgiTexture> textures, DdgiStatus& status) {
    status = {};
    if (mImpl && mImpl->pipelines) {
        auto& retired = mImpl->pipelines->frames.at(slot);
        retired.di.reset();
        retired.receiver.reset();
        if (mImpl->materials && retired.materials.use_count() == 1)
            mImpl->spare = std::move(retired.materials->entries);
        retired.materials.reset();
    }
    if (!scene || !extent.width || !extent.height) {
        Invalidate();
        return false;
    }

    try {
        if (!mImpl) mImpl = std::make_unique<Impl>();
        auto& state = *mImpl;
        if (!state.pipelines) state.pipelines = std::make_unique<Pipelines>(window, allocator, frames, true);
        auto& pipes = *state.pipelines;
        auto& frame = pipes.frames.at(slot);
        const auto rigid = scene->LightingInputs();
        // Include the animated suffix only for solvers which read hit materials.
        const auto hits = includeMaps ? scene->SurfaceInputs() : rigid;
        const bool adaptive = render.unifiedDi && render.adaptiveUnifiedDi;
        const bool enhanced = adaptive && render.enhancedEmitterDi;
        const auto safe = [](float v, float lo, float hi, float fallback) {
            return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
        };
        const float range = safe(render.emitterRange, .5f, 2.f, 1.35f);
        // Index a conservative radius tier. Editing a slider within a tier
        // updates constants without re-uploading all city lights.
        const float ceiling = enhanced ? (range <= 1.f ? 1.f : range <= 1.5f ? 1.5f : 2.f) : 0.f;
        state.changed = !state.materials || ceiling != state.rangeCeiling || includeMaps != state.maps || hits.layoutChanged ||
            hits.materialsChanged || rigid.rigidCutoutsChanged || MovedDdgiEmitter(rigid.moved, model);
        bool changedIndex = false;
        if (state.changed) {
            auto data = BuildDdgiMaterials(hits.batches, geometry, model, includeMaps ? textures : std::span<const DdgiTexture>{},
                true, state.materials ? state.materials->cache.get() : nullptr, rigid.cutouts != 0, false, &state.sources, ceiling);
            state.rangeCeiling = ceiling;
            changedIndex = !data.reuseEmitters;
            auto next = std::make_shared<Materials>();
            next->emitterCount = data.emitterCount;
            next->cache = std::move(data.cache);
            if (data.emitterCount) {
                next->entries = std::move(state.spare);
                next->entries.Update(allocator, std::move(data.materials), pipes.maxStorage);
                if (data.reuseTexels) {
                    next->texels = state.materials->texels;
                    next->texelBytes = state.materials->texelBytes;
                } else {
                    next->texels = std::make_shared<lut::Buffer>(Upload(allocator, data.texels, pipes.maxStorage));
                    next->texelBytes = data.texels.size() * sizeof(std::uint32_t);
                }
                next->bytes = next->texelBytes + next->entries.records.size() * sizeof(DdgiMaterial);
            }
            state.materials = std::move(next);
            state.maps = includeMaps;
        }
        frame.materials = state.materials;
        status.emitterCount = state.materials->emitterCount;
        state.clear = state.reset != reset || changedIndex;
        state.reset = reset;
        state.inputs = inputs;
        state.extent = extent;
        state.slot = slot;
        const bool shareVisibility = enhanced && render.stableEmitterDi && render.localSpecularVisibility;
        const bool inspect = shareVisibility && render.localVisibilityOnly;
        const bool only = render.emitterOnly || inspect;
        const float intensity = std::isfinite(render.emitterIntensity) ? std::clamp(render.emitterIntensity, 0.f, 4.f) : 1.f;
        const float share = std::isfinite(render.localLightShare) ? std::clamp(render.localLightShare, .1f, .9f) : .5f;
        auto settings = render.IndependentEmitterSettings();
        state.only = only;
        state.recorded = false;
        state.composite.flags = {};
        status.bytes = state.materials->bytes;
        const bool hasStatic = status.emitterCount && intensity > 0.f;
        const glm::vec4 modelControls = enhanced ? glm::vec4(range * range,
            safe(render.emitterDirection, 0.f, 1.f, .65f),
            1.f - .5f * safe(render.emitterCalibration, 0.f, 1.f, .5f), intensity) : glm::vec4(0.f);
        const bool stable = enhanced && hasStatic && render.stableEmitterDi;
        const glm::vec4 gloss = enhanced ? glm::vec4(safe(render.emitterSpecular, 0.f, 2.f, .7f),
            safe(render.emitterRoughness, .06f, .6f, .18f),
            stable ? safe(render.emitterSpecularImportance, 0.f, 1.f, .8f) : 0.f,
            stable ? safe(render.emitterSpecularResponse, 0.f, 1.f, .8f) : 0.f) : glm::vec4(0.f);
        const bool modelChanged = state.emitterModel != modelControls;
        state.emitterModel = modelControls;
        Parameters params{};
        std::uint32_t mask = 0;
        if (render.unifiedDi) {
            // Dense IDs are private to this pass. Keep the original slot mask
            // for Deferred and do not modify the lights seen by GI or glass.
            for (std::uint32_t i = 0; i < std::min(camera.lightCount, MAX_LIGHTS); ++i) {
                auto light = camera.lights[i];
                if (light.position.w == 0.f || light.color.a <= 0.f ||
                    std::max({light.color.r, light.color.g, light.color.b}) <= 0.f) continue;
                if (light.position.w == float(LightType::Point)) ++status.pointCount;
                else if (light.position.w == float(LightType::Spot)) ++status.spotCount;
                else continue;
                mask |= 1u << i;
                const auto index = params.work.w++;
                const bool linked = light.position.w == float(LightType::Point) && light.params.w == kLinkedPointShadow;
                light.params.w = (localShadowMask & (1u << i)) ? (linked ? kLinkedPointShadow : 1.f) : 0.f;
                params.lights[index] = light;
                auto& old = state.previousLocals[index];
                // Restrict history rejection for moving headlights to their
                // previous and current footprints, not the whole city.
                if (std::memcmp(&light, &old, sizeof(light)) != 0) {
                    params.work.x |= 1u << index;
                    params.workList[index] = glm::floatBitsToUint(glm::vec4(glm::vec3(old.position), old.direction.w));
                    if (adaptive)
                        params.workList[16 + index] = glm::floatBitsToUint(glm::vec4(glm::vec3(old.direction),
                            old.position.w == float(LightType::Spot) ? old.params.y : -2.f));
                    old = light;
                }
            }
        }
        // Select a stable subset of shadow casters. Prefer the bike's spotlight
        // over fill lights. A distant lamp whose sphere cannot reach the receiver
        // range never consumes a slot. No per-frame random light replacement.
        const float distance = safe(render.localVisibilityDistance, 1.f, 150.f, 32.f);
        // A zero radius is exactly the adaptive hard path. Quantize once
        // for both Deferred and DI, and invalidate history on effective edits.
        const int mode = std::clamp(render.localVisibilityMode, 0, 3);
        const float reuse = mode ? safe(render.localVisibilityReuse, 0.f, 1.f, .85f) : 0.f;
        const float radius = mode >= 2 ? safe(render.localLightRadius, 0.f, 1.f, .08f) : 0.f;
        const auto quality = glm::packUnorm2x16(glm::vec2(reuse, radius));
        // Encode tan(angular radius) once for both shadow consumers. 3 degrees
        // fits in 15 bits at this scale. Bit 15 caps partial disks at four taps.
        // Preserve the 12.8 code for zero cutoff with refinement, and 12.7 for a point.
        std::uint32_t penumbra = 0;
        if (mode == 3 && (quality >> 16)) {
            const float angle = safe(render.localPenumbraAngle, 0.f, 3.f, .6f);
            penumbra = static_cast<std::uint32_t>(std::tan(glm::radians(angle)) * 524288.f + .5f);
            if (!render.localPenumbraRefine) penumbra |= 0x8000u;
        }
        std::uint32_t sharedMask = 0;
        if (shareVisibility) {
            int remaining = std::clamp(render.localVisibilityBudget, 1, 4);
            for (auto type : {LightType::Spot, LightType::Point}) {
                for (std::uint32_t i = 0; i < MAX_LIGHTS && remaining; ++i) {
                    const auto bit = 1u << i;
                    if (!(mask & localShadowMask & bit)) continue;
                    const auto& light = camera.lights[i];
                    if (light.position.w != float(type) || light.params.z <= 0.f ||
                        glm::length(glm::vec3(light.position) - glm::vec3(camera.cameraPos)) >= distance + light.direction.w)
                        continue;
                    sharedMask |= bit;
                    --remaining;
                }
            }
            // Deferred uses sparse scene slots. The reservoir uses dense local
            // IDs. Map each to the same flag in the two spare scene-mask channels.
            for (std::uint32_t bits = sharedMask; bits; bits &= bits - 1u) {
                const auto lower = (bits & (0u - bits)) - 1u;
                auto& entry = params.workList[32 + std::popcount(mask & lower)];
                entry.x = 1u << std::popcount(sharedMask & lower);
                entry.y = quality >> 16;
                entry.z = glm::floatBitsToUint(distance);
                entry.w = penumbra;
            }
        }
        const auto previousMask = state.sampledMask;
        state.sampledMask = 0;
        if (!hasStatic && !mask) {
            state.di = {};
            state.receiver.reset();
            state.capacity = 0;
            return only;
        }

        // Same 4 px grid at 720p as Balanced DDGI, independent of GI presets.
        const auto step = std::clamp((extent.height + 203u) / 204u, 2u, 8u);
        const auto width = (extent.width + step - 1) / step;
        const auto height = (extent.height + step - 1) / step;
        const VkDeviceSize planeBytes = VkDeviceSize(width) * height * 16;
        // Two alternating planes carry the Fresnel coefficients. Stay within
        // the existing 64 MiB history budget even on a very large viewport.
        const bool specular = hasStatic && gloss.x > 0.f && planeBytes * 9 <= (64u << 20) &&
            planeBytes * 3 <= pipes.maxStorage;
        const VkDeviceSize bytes = planeBytes * (specular ? 3 : 1);
        if (bytes > pipes.maxStorage) throw lut::Error("Static emitter grid exceeds storage limit");
        if (bytes > state.capacity) {
            state.receiver = std::make_shared<lut::Buffer>(lut::create_buffer(allocator, bytes,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 0, VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE));
            state.capacity = bytes;
        }
        frame.receiver = state.receiver;
        state.composite.flags = {0u, 0u, step, width};
        params.revision.y = (hasStatic ? 128u : 0u) | 256u; // Indexed lights, additive composite.
        // A static-only scene has no local rays. Show an empty visibility
        // diagnostic there instead of showing the isolated emitter radiance.
        if (inspect) params.revision.y |= 4096u;
        params.eye = glm::vec4(glm::vec3(camera.cameraPos), 0.f);
        params.spacing.w = DdgiSettings{}.radianceClamp;
        params.settings.w = intensity;
        params.cutouts = rigid.cutouts;
        if ((settings.skinnedOcclusion || sharedMask) && hits.skinCasters)
            params.skinMask = (std::uint32_t(rigid.batches.size()) << 8) | (rigid.cutouts ? 0x28u : 0x08u);
        // The independent pass has no probe feedback. Reuse that vec4 and the
        // spare work list for DI controls and previous cones without growing the UBO.
        if (adaptive) {
            params.feedback = {
                std::isfinite(render.diImportance) ? std::clamp(render.diImportance, 0.f, 1.f) : .85f,
                std::isfinite(render.diStability) ? std::clamp(render.diStability, 0.f, 1.f) : .8f,
                float(std::clamp(render.diVisibilityBudget, 1, 4)),
                stable ? float(std::clamp(render.emitterSpecularHistory, 1, 64)) : 1.f};
        }
        const bool newDistribution = modelChanged || state.gloss != gloss || state.stable != stable ||
            sharedMask != state.localMask || (sharedMask && (state.localDistance != distance ||
                state.localQuality != quality || state.localPenumbra != penumbra)) ||
            mask != previousMask || params.feedback != state.adaptiveControls ||
            (mask && (share != state.localShare || intensity != state.staticGain));
        PrepareSampler(state, window, allocator, settings, camera, extent, step, true,
            changedIndex || newDistribution, params, status, adaptive, enhanced, stable);
        state.gloss = gloss;
        state.stable = stable;
        if (enhanced && hasStatic) {
            params.revision.y |= 1024u;
            params.basis = modelControls;
            params.fine = gloss; // Direct pass has no probe cascade.
            if (specular && status.restirActive) {
                // 12.5 reads all previous highlights during generation, then
                // writes history during shading. The other plane is immutable
                // fresh data for the spatial gather. 12.4 keeps ping-pong.
                params.work.y = stable ? params.diCells : (1u + (params.diOptions.w & 1u)) * params.diCells;
                params.work.z = 3u * params.diCells - params.work.y;
            }
        }
        state.adaptiveControls = params.feedback;
        state.localMask = sharedMask;
        state.localQuality = quality;
        state.localPenumbra = penumbra;
        state.localDistance = distance;
        if (mask && status.restirActive) {
            status.unifiedActive = true;
            status.localVisibilityMask = sharedMask;
            status.localVisibilityQuality = sharedMask ? quality : 0u;
            status.localPenumbra = sharedMask ? penumbra : 0u;
            if (sharedMask) params.revision.y |= 2048u;
            state.sampledMask = mask;
            state.localShare = share;
            state.staticGain = intensity;
            params.revision.y |= 512u;
            state.fallbackRevision = params.revision;
            state.fallbackRevision.y &= ~(2048u | 4096u);
            params.diRows.w = share;
            params.settings.x = intensity; // Only the static proposal is scaled.
            params.settings.w = 1.f;
        } else if (!hasStatic) {
            // Allocation failure with no static source: stay on Deferred.
            state.composite.flags = {};
            return only;
        }
        Check(vmaCopyMemoryToAllocation(allocator.allocator, &params, frame.parameters.allocation, 0, sizeof(params)),
            "static emitter upload");
        pipes.Bind(window.device, frame, hits, inputs);
        status.bytes += state.capacity + status.restirBytes + frames * sizeof(Parameters);
        status.active = true;
        return true;
    } catch (const std::exception& error) {
        // Do not tag any hits unless the replacement pass is ready.
        Invalidate();
        status = {};
        status.message = error.what();
        return false;
    }
}

// Main-view pipeline creation can fail after the emitter upload. Restore
// 12.5 in this frame slot before dispatch, including the debug composite.
void StaticEmitterRenderer::CancelLocalVisibility(const lut::Allocator& allocator, bool emitterOnly) {
    auto& state = *mImpl;
    auto& frame = state.pipelines->frames.at(state.slot);
    state.only = emitterOnly;
    Check(vmaCopyMemoryToAllocation(allocator.allocator, &state.fallbackRevision, frame.parameters.allocation,
        offsetof(Parameters, revision), sizeof(state.fallbackRevision)), "local visibility fallback");
}

void StaticEmitterRenderer::Record(VkCommandBuffer cmd, const glm::mat4& viewProjection,
    const ImageAndView& output, bool backdrop, FrameGraph* frameGraph, bool source) {
    SetReceiverCamera(*mImpl, viewProjection);
    BeginReceiverComposite(*mImpl, cmd, output, backdrop, frameGraph, true, !source && mImpl->only,
        !mImpl->recorded, source);
    mImpl->recorded = true;
    vkCmdEndRendering(cmd);
}

} // namespace engine
