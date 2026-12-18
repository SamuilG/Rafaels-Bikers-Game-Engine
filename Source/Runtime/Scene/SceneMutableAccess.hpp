#pragma once

#include <flecs.h>
#include <algorithm>
#include <span>
#include <unordered_set>
#include <vector>

namespace engine {

// A Flecs table monitor sees set(), modified(), structural changes and
// writable queries, but a C++ get_mut() can return a reference that the
// caller edits later without any notification. Only revisit these rows.
struct SceneMutableAccess {
    struct Rows {
        struct Row {
            uint64_t table;
            size_t index;
        };
        std::unordered_set<flecs::entity_t> exposed;
        std::vector<Row> rows;

        void Resolve(const ecs_world_t* world) {
            rows.clear();
            for (auto it = exposed.begin(); it != exposed.end();) {
                // Look up current generation and row after moves/removals.
                const auto* record = ecs_is_alive(world, *it) ? ecs_record_find(world, *it) : nullptr;
                if (!record || !record->table) {
                    it = exposed.erase(it);
                } else {
                    rows.push_back({flecs_table_id(record->table), size_t(ECS_RECORD_TO_ROW(record->row))});
                    ++it;
                }
            }
            std::sort(rows.begin(), rows.end(), [](Row a, Row b) {
                return a.table == b.table ? a.index < b.index : a.table < b.table;
            });
        }

        std::span<const Row> ForTable(uint64_t table) const {
            const auto range = std::ranges::equal_range(rows, table, {}, &Row::table);
            return {range.begin(), range.end()};
        }
    };

    Rows transforms, rigid;
};

// Keep the specializations inline beside each component's definition so
// all clients (including standalone worlds without a cache) agree. Delegate
// to Flecs' public untyped overload; no events are emitted for mere reads.
template<class T, bool Transform = false, bool Rigid = true>
T* MutableSceneComponent(const flecs::entity_view& entity) {
    auto world = entity.world();
    auto* value = static_cast<T*>(entity.try_get_mut(world.id<T>()));
    if (value && world.id_if_registered<SceneMutableAccess>()) {
        if (auto* watches = world.try_get_mut<SceneMutableAccess>()) {
            if constexpr (Transform) watches->transforms.exposed.insert(entity.id());
            if constexpr (Rigid) watches->rigid.exposed.insert(entity.id());
        }
    }
    return value;
}
} // namespace engine
