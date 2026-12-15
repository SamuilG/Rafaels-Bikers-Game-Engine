#pragma once

#include "../../Scene/RenderBatch.hpp"
#include "../../Scene/model_loader/engine_model.hpp"
#include "SceneEffects.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <execution>
#include <limits>
#include <span>
#include <vector>

namespace engine {

struct PortalGroundMaterialSample {
    uint32_t materialIndex = UINT32_MAX;
    float height = std::numeric_limits<float>::lowest();
    glm::vec2 uv{0.0f};
    glm::vec2 uvPerX{0.0f};
    glm::vec2 uvPerZ{0.0f};
};

struct PortalGroundSurface {
    static constexpr int kResolution = 128;
    static constexpr float kMissing = -1000.0f;
    std::array<float, kResolution * kResolution> heights{};
    std::vector<PortalGroundMaterialSample> materials;
    float spacing = 0.0f;

    // Large city meshes span many streets. Keep bounds for consecutive source
    // triangles so sampling can skip distant streets without changing UVs or
    // the order of coplanar material hits. Slots belong to the uploaded model.
    void PrepareMeshes(uint32_t firstSlot, std::span<const EngineMesh> meshes) {
        if (firstSlot + meshes.size() > mRanges.size()) mRanges.resize(firstSlot + meshes.size());
        std::for_each(std::execution::par, meshes.begin(), meshes.end(), [&](const EngineMesh& mesh) {
            auto& ranges = mRanges[firstSlot + size_t(&mesh - meshes.data())];
            ranges.clear();
            if (mesh.isSkinned || mesh.indices.size() < 512 * 3) return;
            ranges.reserve((mesh.indices.size() + kRangeIndices - 1) / kRangeIndices);
            for (size_t first = 0; first < mesh.indices.size(); first += kRangeIndices) {
                const size_t end = std::min(first + kRangeIndices, mesh.indices.size());
                glm::vec3 low(std::numeric_limits<float>::max()), high(std::numeric_limits<float>::lowest());
                for (size_t i = first; i < end; ++i) {
                    const auto index = mesh.indices[i];
                    if (index >= mesh.positions.size()) {
                        ranges.clear(); // Fall back to per-triangle validity checks.
                        return;
                    }
                    low = glm::min(low, mesh.positions[index]);
                    high = glm::max(high, mesh.positions[index]);
                }
                const auto center = (low + high) * 0.5f;
                ranges.push_back({center, glm::max(high - center, center - low)});
            }
        });
    }

    void ForgetMesh(uint32_t slot) {
        if (slot < mRanges.size()) std::vector<RenderBounds>().swap(mRanges[slot]);
    }

    bool Build(const PortalWaveVisual& wave, std::span<const RenderBatch> batches,
        const EngineModel& model, uint32_t riderBody, std::span<const glm::vec2> materialPoints = {}) {
        heights.fill(kMissing);
        materials.assign(materialPoints.size(), {});
        const float extent = wave.maxRadius + 1.7f * wave.width;
        spacing = std::max(0.32f, 2.0f * extent / float(kResolution - 1));
        const float half = spacing * float(kResolution - 1) * 0.5f;
        // Use the nearby walking surface. This avoids projecting a ground effect onto
        // overhead roofs or into a different floor far below the portal exit.
        constexpr float bottom = -12.0f;
        constexpr float top = 1.6f;
        const glm::vec3 limitMin(-half, bottom, -half);
        const glm::vec3 limitMax(half, top, half);

        // The fixed slab centers are binned in the same coordinates as the
        // height field, so each triangle just visits the centers it can cover.
        std::array<int, kResolution * kResolution> firstSample;
        firstSample.fill(-1);
        std::vector<int> nextSample(materialPoints.size());
        for (size_t i = 0; i < materialPoints.size(); ++i) {
            const auto point = glm::clamp(glm::ivec2(materialPoints[i]), glm::ivec2(0), glm::ivec2(kResolution - 1));
            const auto cell = size_t(point.y * kResolution + point.x);
            nextSample[i] = firstSample[cell];
            firstSample[cell] = int(i);
        }

        std::vector<const RenderBatch*> nearby;
        for (const auto& batch : batches) {
            if (batch.isSkinned || batch.isPortalClone || batch.meshIndex >= model.meshes.size() ||
                (riderBody != UINT32_MAX && batch.compoundBodyID == riderBody)) continue;
            const auto& mesh = model.meshes[batch.meshIndex];
            const auto bounds = batch.bounds.Valid() ? batch.bounds :
                TransformBounds(mesh.localAabbMin, mesh.localAabbMax, batch.transform);
            const auto center = bounds.center - wave.origin;
            if (glm::any(glm::lessThan(center + bounds.halfExtent, limitMin)) ||
                glm::any(glm::greaterThan(center - bounds.halfExtent, limitMax))) continue;
            if (batch.materialIndex < model.materials.size() && model.materials[batch.materialIndex].RequiresBlending()) continue;
            nearby.push_back(&batch);
        }
        if (nearby.empty()) return false;

        // Adjacent parts often belong to the same dense street. Interleave
        // nearby meshes among bounded, independent rasters and merge on the
        // render thread. No worker holds scene references after Build returns.
        struct Raster {
            std::array<float, kResolution * kResolution> heights;
            std::vector<PortalGroundMaterialSample> materials;
            std::vector<size_t> owners;
            bool hasSurface = false;
        };
        const size_t count = std::clamp<size_t>((nearby.size() + 19) / 20, 1, 16);
        std::vector<Raster> rasters(count);
        const auto rasterize = [&](Raster& raster, size_t owner) {
            const auto& batch = *nearby[owner];
            const auto& mesh = model.meshes[batch.meshIndex];
            const auto relative = [&](const glm::vec3& p) {
                return glm::vec3(batch.transform * glm::vec4(p, 1.0f)) - wave.origin;
            };
            const auto axisX = glm::abs(glm::vec3(batch.transform[0]));
            const auto axisY = glm::abs(glm::vec3(batch.transform[1]));
            const auto axisZ = glm::abs(glm::vec3(batch.transform[2]));
            const auto outside = [&](const glm::vec3& localCenter, const glm::vec3& localRadius) {
                const auto center = relative(localCenter);
                const auto radius = axisX * localRadius.x + axisY * localRadius.y + axisZ * localRadius.z;
                return glm::any(glm::lessThan(center + radius, limitMin)) ||
                    glm::any(glm::greaterThan(center - radius, limitMax));
            };
            const auto* ranges = batch.meshIndex < mRanges.size() ? &mRanges[batch.meshIndex] : nullptr;
            for (size_t i = 0; i + 2 < mesh.indices.size();) {
                if (ranges && i % kRangeIndices == 0 && i / kRangeIndices < ranges->size()) {
                    const auto& range = (*ranges)[i / kRangeIndices];
                    if (outside(range.center, range.halfExtent)) {
                        i += kRangeIndices;
                        continue;
                    }
                }
                const auto ia = mesh.indices[i], ib = mesh.indices[i + 1], ic = mesh.indices[i + 2];
                i += 3;
                if (std::max({ia, ib, ic}) >= mesh.positions.size()) continue;
                const glm::vec3 a = relative(mesh.positions[ia]), b = relative(mesh.positions[ib]),
                    c = relative(mesh.positions[ic]);
                const glm::vec3 low = glm::min(a, glm::min(b, c));
                const glm::vec3 high = glm::max(a, glm::max(b, c));
                if (glm::any(glm::lessThan(high, limitMin)) || glm::any(glm::greaterThan(low, limitMax))) continue;
                const glm::vec3 face = glm::cross(b - a, c - a);
                if (std::abs(face.y) < 0.000001f || face.y * face.y < 0.48f * glm::dot(face, face)) continue;
                const auto gridFloor = [half, this](float x) { return int(std::floor((x + half) / spacing)); };
                const int xMin = std::max(0, gridFloor(low.x - 0.0001f));
                const int xMax = std::min(kResolution - 1, gridFloor(high.x + 0.0001f));
                const int zMin = std::max(0, gridFloor(low.z - 0.0001f));
                const int zMax = std::min(kResolution - 1, gridFloor(high.z + 0.0001f));
                const float scale = -1.0f / face.y;
                const auto barycentrics = [a, b, c, scale](float dx, float dz) {
                    return glm::vec2((dx * (c.z - a.z) - dz * (c.x - a.x)) * scale,
                        ((b.x - a.x) * dz - (b.z - a.z) * dx) * scale);
                };
                const auto heightAt = [a, b, c](glm::vec2 bary) {
                    if (bary.x < -0.0001f || bary.y < -0.0001f || bary.x + bary.y > 1.0001f) return kMissing;
                    const float height = a.y + (b.y - a.y) * bary.x + (c.y - a.y) * bary.y;
                    return height >= bottom && height <= top ? height : kMissing;
                };
                const bool hasUv = std::max({ia, ib, ic}) < mesh.texcoords.size();
                const glm::vec2 uv = hasUv ? mesh.texcoords[ia] : glm::vec2(0.0f);
                const glm::vec2 uvB = hasUv ? mesh.texcoords[ib] - uv : glm::vec2(0.0f);
                const glm::vec2 uvC = hasUv ? mesh.texcoords[ic] - uv : glm::vec2(0.0f);
                for (int z = zMin; z <= zMax; ++z) {
                    const float dz = float(z) * spacing - half - a.z;
                    for (int x = xMin; x <= xMax; ++x) {
                        const float dx = float(x) * spacing - half - a.x;
                        const auto cell = size_t(z * kResolution + x);
                        const float height = heightAt(barycentrics(dx, dz));
                        if (height > kMissing) {
                            raster.heights[cell] = std::max(raster.heights[cell], height);
                            raster.hasSurface = true;
                        }
                        for (int point = firstSample[cell]; point >= 0; point = nextSample[point]) {
                            const glm::vec2 world = materialPoints[point] * spacing - half;
                            const glm::vec2 bary = barycentrics(world.x - a.x, world.y - a.z);
                            const float sampleHeight = heightAt(bary);
                            auto& sample = raster.materials[point];
                            if (sampleHeight == kMissing || sampleHeight < sample.height) continue;
                            const auto dxBary = barycentrics(1.0f, 0.0f);
                            const auto dzBary = barycentrics(0.0f, 1.0f);
                            raster.owners[point] = owner;
                            sample = {batch.materialIndex, sampleHeight, uv + uvB * bary.x + uvC * bary.y,
                                uvB * dxBary.x + uvC * dxBary.y, uvB * dzBary.x + uvC * dzBary.y};
                        }
                    }
                }
            }
        };
        std::for_each(std::execution::par, rasters.begin(), rasters.end(), [&](Raster& raster) {
            raster.heights.fill(kMissing);
            raster.materials.resize(materialPoints.size());
            raster.owners.resize(materialPoints.size());
            for (size_t i = size_t(&raster - rasters.data()); i < nearby.size(); i += count)
                rasterize(raster, i);
        });

        bool hasSurface = false;
        std::vector<size_t> owners(materialPoints.size());
        for (const auto& raster : rasters) {
            hasSurface |= raster.hasSurface;
            for (size_t i = 0; i < heights.size(); ++i)
                heights[i] = std::max(heights[i], raster.heights[i]);
            for (size_t i = 0; i < materials.size(); ++i) {
                // Coplanar decals and road markings retain the original last-hit order.
                const auto& sample = raster.materials[i];
                if (sample.height < materials[i].height ||
                    (sample.height == materials[i].height && raster.owners[i] < owners[i])) continue;
                materials[i] = sample;
                owners[i] = raster.owners[i];
            }
        }
        return hasSurface;
    }

private:
    static constexpr size_t kRangeIndices = 32 * 3;
    std::vector<std::vector<RenderBounds>> mRanges;
};

} // namespace engine
