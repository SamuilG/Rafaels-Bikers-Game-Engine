#include "ClusterLodCache.hpp"

#define XXH_STATIC_LINKING_ONLY
#include <ThirdParty/zstd/src/common/xxhash.h>
#include <filesystem>
#include <fstream>
#include <random>
#include <stdexcept>
#include <type_traits>

namespace engine {
namespace {
namespace fs = std::filesystem;
using Entries = std::span<const ClusterLodCacheEntry>;

// Local, native-endian data. Bump the version when changing the layout,
// meshlet partitioning, simplification settings or acceptance tests.
constexpr uint64_t Magic = 0x444f4c4352455453ull; // STERCLOD
constexpr uint64_t Version = 2;
constexpr uint64_t MaxBytes = 384ull << 20;
using Header = std::array<uint64_t, 5>; // signature, version, source, count, checksum
static_assert(sizeof(Meshlet) == 64 && sizeof(ClusterLod::Group) == 40);

fs::path Path(uint64_t key) {
    return fs::path("Intermediate/ClusterLodCache") / (std::to_string(key) + ".clod");
}

void Check(bool valid) {
    if (!valid) throw std::runtime_error("Invalid cluster LOD cache");
}

// The renderer indexes these buffers directly. Check every range and
// parent link, even for a payload whose checksum matches.
struct Subtree {
    uint64_t indices = 0;
    uint32_t height = 1;
};
void Validate(const ClusterLodCacheEntry& e, std::vector<Subtree>& children) {
    const auto& lod = *e.lod;
    const auto& leaves = *e.leaves;
    const size_t n = e.mesh->indices.size();
    const auto validBox = [](const auto& box) {
        for (int i = 0; i < 3; ++i)
            if (box.halfExtent[i] < 0 || !std::isfinite(std::abs(box.center[i]) + box.halfExtent[i]))
                return false;
        return true;
    };
    Check(e.ordered->size() == (e.split ? n : 0) && e.split == !leaves.empty());
    const auto vertices = e.mesh->positions.size();
    for (auto v : *e.ordered) Check(v < vertices);
    for (auto v : lod.indices) Check(v < vertices);
    size_t cursor = 0, firstVertex = 0;
    for (const auto& leaf : leaves) {
        Check(validBox(leaf) && leaf.firstIndex == cursor && leaf.indexCount && leaf.indexCount % 3 == 0 &&
            leaf.indexCount <= Meshlet::MaxTriangles * 3 && leaf.firstVertex == firstVertex &&
            leaf.vertexCount && leaf.vertexCount <= Meshlet::MaxVertices && leaf.vertexCount <= leaf.indexCount &&
            leaf.materialIndex == e.mesh->materialIndex);
        cursor += leaf.indexCount;
        firstVertex += leaf.vertexCount;
    }
    Check(cursor == e.ordered->size());
    Check((lod.leafParents.empty() && lod.groups.empty()) ||
        lod.leafParents.size() == std::max<size_t>(1, leaves.size()));
    children.assign(lod.groups.size(), Subtree{});
    for (size_t i = 0; i < lod.leafParents.size(); ++i) {
        const auto p = lod.leafParents[i];
        if (p == ClusterLod::Root) continue;
        Check(p < lod.groups.size());
        children[p].indices += e.split ? leaves[i].indexCount : n;
    }
    cursor = 0;
    for (size_t i = 0; i < lod.groups.size(); ++i) {
        const auto& g = lod.groups[i];
        Check(validBox(g) && g.firstIndex == cursor && g.indexCount && g.indexCount % 3 == 0 &&
            g.indexCount < children[i].indices && g.error > 0 && std::isfinite(g.error));
        cursor += g.indexCount;
        if (g.parent != ClusterLod::Root) {
            Check(g.parent > i && g.parent < lod.groups.size() && lod.groups[g.parent].error > g.error);
            // The GPU walks at most three ancestors on a miss. Bounding
            // the number of groups alone cannot bound a single deep chain.
            Check(children[i].height < 3);
            auto& parent = children[g.parent];
            parent.indices += g.indexCount;
            parent.height = std::max(parent.height, children[i].height + 1);
        }
    }
    Check(cursor == lod.indices.size());
}

// Stream directly into the target vectors. Bound each allocation by both
// the actual file length and what the current source mesh can generate.
template<bool Read>
uint64_t Payload(std::fstream& file, Entries entries, uint64_t remaining) {
    XXH64_state_t hash{};
    XXH64_reset(&hash, 0);
    auto bytes = [&](void* ptr, size_t size) {
        if (!size) return;
        Check(size <= remaining);
        if constexpr (Read) file.read(static_cast<char*>(ptr), size);
        else file.write(static_cast<char*>(ptr), size);
        XXH64_update(&hash, ptr, size);
        remaining -= size;
    };
    auto array = [&]<class T>(std::vector<T>& values, size_t limit) {
        static_assert(std::is_trivially_copyable_v<T>);
        uint32_t count = uint32_t(values.size());
        bytes(&count, sizeof(count));
        Check(count <= limit && count <= remaining / sizeof(T));
        if constexpr (Read) values.resize(count);
        else Check(count == values.size());
        bytes(values.data(), count * sizeof(T));
    };
    std::vector<Subtree> children;
    for (const auto& e : entries) {
        const auto n = e.mesh->indices.size();
        array(*e.ordered, e.split ? n : 0);
        // A triangle can add at most 3 vertices. All but the last meshlet
        // must fill at least MaxVertices - 2 slots before a split.
        array(*e.leaves, e.split ? n / (Meshlet::MaxVertices - 2) + 1 : 0);
        const auto leaves = std::max<size_t>(1, e.leaves->size());
        array(e.lod->leafParents, leaves);
        array(e.lod->groups, 3 * leaves);
        array(e.lod->indices, 3 * n);
        Validate(e, children);
    }
    if constexpr (Read) Check(!remaining);
    return XXH64_digest(&hash);
}
} // namespace

uint64_t ClusterLodCacheKey(Entries entries) {
    XXH64_state_t hash{};
    XXH64_reset(&hash, Version);
    auto add = [&](uint64_t v) { XXH64_update(&hash, &v, sizeof(v)); };
    auto array = [&]<class T>(const std::vector<T>& v) {
        add(v.size());
        if (!v.empty()) XXH64_update(&hash, v.data(), v.size() * sizeof(T));
    };
    add(entries.size());
    for (const auto& e : entries) {
        add(e.split);
        add(e.mesh->materialIndex);
        add(e.mesh->isSkinned);
        array(e.mesh->positions);
        array(e.mesh->normals);
        array(e.mesh->texcoords);
        array(e.mesh->indices);
    }
    return XXH64_digest(&hash);
}

bool LoadClusterLodCache(uint64_t key, Entries entries) try {
    if (entries.empty()) return false;
    std::fstream file(Path(key), std::ios::binary | std::ios::in | std::ios::ate);
    if (!file) return false;
    file.exceptions(std::ios::failbit | std::ios::badbit);
    const auto size = uint64_t(file.tellg());
    if (size < sizeof(Header) || size > MaxBytes) return false;
    file.seekg(0);
    Header h;
    file.read(reinterpret_cast<char*>(h.data()), sizeof(h));
    if (h[0] != Magic || h[1] != Version || h[2] != key || h[3] != entries.size()) return false;
    Check(h[4] == Payload<true>(file, entries, size - sizeof(h)));
    return true;
} catch (const std::exception&) {
    for (const auto& e : entries) {
        std::vector<uint32_t>().swap(*e.ordered);
        std::vector<Meshlet>().swap(*e.leaves);
        *e.lod = {};
    }
    return false;
}

bool SaveClusterLodCache(uint64_t key, Entries entries) try {
    if (entries.empty()) return false;
    const auto path = Path(key);
    fs::create_directories(path.parent_path());
    auto temp = path;
    temp += "." + std::to_string(std::random_device{}()) + ".tmp";
    std::fstream file(temp, std::ios::binary | std::ios::out | std::ios::noreplace);
    if (!file) return false;
    try {
        file.exceptions(std::ios::failbit | std::ios::badbit);
        Header h{Magic, Version, key, entries.size(), 0};
        file.write(reinterpret_cast<const char*>(h.data()), sizeof(h));
        h[4] = Payload<false>(file, entries, MaxBytes - sizeof(h));
        file.seekp(0);
        file.write(reinterpret_cast<const char*>(h.data()), sizeof(h));
        file.close();
        fs::rename(temp, path);
        return true;
    } catch (const std::exception&) {
        file.exceptions(std::ios::goodbit);
        if (file.is_open()) file.close();
        std::error_code ignored;
        fs::remove(temp, ignored);
        return false;
    }
} catch (const std::exception&) {
    return false;
}

} // namespace engine
