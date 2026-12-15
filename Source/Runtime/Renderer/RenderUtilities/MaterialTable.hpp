#pragma once

#include "../../Scene/RenderBatch.hpp"
#include "../../Scene/model_loader/engine_model.hpp"
#include <unordered_map>

namespace engine {
// Append instance slots only to this frame's draw list. Original model slots
// stay stable across asset retirement, editor/play worlds and portal cameras.
class MaterialTable {
public:
    struct Slot {
        uint32_t source;
        MaterialInstance value;
    };

    explicit MaterialTable(const std::vector<EngineMaterial>& sources) : mSources(sources) {}

    void Resolve(std::vector<RenderBatch>& batches) {
        for (auto& batch : batches) {
            if (!batch.materialInstance || batch.materialIndex >= mSources.size()) continue;
            const auto& value = *batch.materialInstance;
            if (!value.Valid()) continue;
            const auto source = batch.materialIndex;
            const auto [begin, end] = mEntities.equal_range(batch.entityId);
            auto match = begin;
            for (; match != end; ++match) {
                const auto& slot = mSlots[match->second];
                if (slot.source == source && slot.value == value) break;
            }
            if (match != end) {
                batch.materialIndex = static_cast<uint32_t>(mSources.size() + match->second);
                continue;
            }
            if (mSlots.empty()) mResolved = mSources;
            mEntities.emplace(batch.entityId, mSlots.size());
            mSlots.push_back({source, value});
            auto mat = mSources[source];
            mat.baseColorFactor = glm::vec4(glm::vec3(value.baseColorFactor), mat.baseColorFactor.a);
            mat.emissiveFactor = glm::vec4(value.emissiveFactor, mat.emissiveFactor.a);
            mat.metallicFactor = value.metallicFactor;
            mat.roughnessFactor = value.roughnessFactor;
            mat.refractive = value.properties.transmissionFactor > 0.0f;
            batch.materialIndex = static_cast<uint32_t>(mResolved.size());
            mResolved.push_back(mat);
        }
    }

    const std::vector<Slot>& Slots() const { return mSlots; }
    const std::vector<EngineMaterial>& Materials() const { return mSlots.empty() ? mSources : mResolved; }

private:
    const std::vector<EngineMaterial>& mSources;
    std::vector<EngineMaterial> mResolved;
    std::vector<Slot> mSlots;
    std::unordered_multimap<uint64_t, std::size_t> mEntities;
};
}
