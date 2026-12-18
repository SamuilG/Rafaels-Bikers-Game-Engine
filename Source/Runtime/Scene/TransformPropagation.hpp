#pragma once

#include "EntityValidity.hpp"
#include "TransformComponents.hpp"
#include <cstring>
#include <span>
#include <stdexcept>
#include <vector>

namespace engine {

// Flecs groups ChildOf by target. All rows in a table share the same chain
// of authored transforms, even if their parent's WorldTransform is still stale.
class TransformPropagation {
public:
    flecs::system Install(flecs::world& world) {
        world.ensure<SceneMutableAccess>();
        return world.system<WorldTransform, const LocalTransform>("UpdateWorldTransform")
            .kind(flecs::OnUpdate)
            .detect_changes() // Use the Flecs iterator that supports skipping clean tables.
            .run([this](flecs::iter& it) { Run(it); });
    }

private:
    void Run(flecs::iter& it) {
        auto scene = it.world();
        auto& exposed = scene.get_mut<SceneMutableAccess>().transforms;
        exposed.Resolve(scene.c_ptr());
        std::size_t index = 0;
        while (it.next()) {
            if (!it.count()) continue;
            const auto count = static_cast<std::size_t>(it.count());
            const auto local = it.field<const LocalTransform>(1);
            auto world = it.field<WorldTransform>(0);
            mAncestors.clear();
            unsigned depth = 1;
            for (auto parent = it.entity(0).parent(); IsEntityAlive(parent); parent = parent.parent()) {
                if (++depth > 256) throw std::runtime_error("Scene hierarchy exceeds 256 levels");
                if (parent.has<LocalTransform>()) mAncestors.push_back(parent.get<LocalTransform>().matrix);
            }

            if (index == mTables.size()) mTables.emplace_back();
            auto& table = mTables[index++];
            const auto id = it.table().id();
            const bool dirty = it.changed();
            const bool root = mAncestors.empty();
            if (!dirty && table.id == id && table.count == count && mAncestors == table.ancestors) {
                bool wrote = false;
                for (const auto row : exposed.ForTable(id)) {
                    const auto i = row.index;
                    if (root) {
                        if (local[i].matrix == world[i].matrix) continue;
                        world[i].matrix = local[i].matrix;
                    } else {
                        if (local[i].matrix == table.locals[i].matrix && world[i].matrix == table.worlds[i].matrix) continue;
                        table.UpdateRow(i, local[i], world[i], mAncestors);
                    }
                    wrote = true;
                }
                if (!wrote) it.skip();
                continue;
            }
            table.id = id;
            table.count = count;

            // skip() suppresses synchronization of Flecs' change monitor too.
            // On a version change acknowledge the table even when its output
            // happens to be identical (e.g. the authored pose was re-applied).
            if (root) {
                table.ancestors.clear();
                // At the root the output itself is the cache.
                static_assert(sizeof(LocalTransform) == sizeof(WorldTransform));
                if (std::memcmp(&local[0], &world[0], count * sizeof(LocalTransform)) == 0) {
                    if (!dirty) it.skip();
                } else {
                    for (std::size_t i = 0; i < count; ++i) world[i].matrix = local[i].matrix;
                }
                continue;
            }

            // Slots follow iteration order. Only values are reused, so table
            // moves, reordered rows and recycled entity IDs are harmless.
            if (!table.Update({&local[0], count}, {&world[0], count}, mAncestors) && !dirty) it.skip();
        }
        mTables.resize(index);
    }

    struct Table {
        uint64_t id = 0;
        size_t count = 0;
        std::vector<LocalTransform> locals;
        std::vector<WorldTransform> worlds;
        std::vector<glm::mat4> ancestors;

        void UpdateRow(size_t i, const LocalTransform& src, WorldTransform& dst, const std::vector<glm::mat4>& parents) {
            locals[i] = src;
            auto transform = src.matrix;
            // Keep the child-to-root multiplication order of scene_hierarchy::World.
            for (const auto& parent : parents) transform = parent * transform;
            dst = worlds[i] = {transform};
        }

        bool Update(std::span<const LocalTransform> src, std::span<WorldTransform> dst,
            const std::vector<glm::mat4>& parents) {
            // Direct get_mut edits need not signal modified(). Check both
            // columns so a direct write to the derived world pose is repaired.
            const bool sameParents = parents == ancestors;
            const auto previousCount = locals.size();
            if (sameParents && previousCount == src.size() &&
                std::memcmp(src.data(), locals.data(), src.size_bytes()) == 0 &&
                std::memcmp(dst.data(), worlds.data(), dst.size_bytes()) == 0) return false;

            if (!sameParents) ancestors = parents;
            locals.resize(src.size());
            worlds.resize(src.size());
            for (std::size_t i = 0; i < src.size(); ++i) {
                if (!sameParents || i >= previousCount || src[i].matrix != locals[i].matrix) {
                    UpdateRow(i, src[i], dst[i], parents);
                } else dst[i] = worlds[i];
            }
            return true;
        }
    };

    std::vector<glm::mat4> mAncestors;
    std::vector<Table> mTables;
};

} // namespace engine
