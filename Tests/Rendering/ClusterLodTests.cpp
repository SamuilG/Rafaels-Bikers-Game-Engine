#include "Runtime/Scene/ClusterLodCache.hpp"
#include <ThirdParty/zstd/src/common/xxhash.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <stdexcept>

using namespace engine;
using Indices = std::span<const uint32_t>;
constexpr uint32_t Root = ClusterLod::Root;

static void Require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

static EngineMesh Grid(uint32_t n) {
    EngineMesh mesh;
    for (uint32_t y = 0; y <= n; ++y) for (uint32_t x = 0; x <= n; ++x) {
        mesh.positions.emplace_back(float(x), float(y), 0.f);
        mesh.normals.emplace_back(0.f, 0.f, 1.f);
        mesh.texcoords.emplace_back(float(x) / n, float(y) / n);
        if (x && y) {
            const auto a = uint32_t(mesh.positions.size()) - n - 3;
            const auto b = a + n + 1;
            mesh.indices.insert(mesh.indices.end(), {a, a + 1, b, b, a + 1, b + 1});
        }
    }
    return mesh;
}

// Interior edges cancel exactly, even if the triangles sharing an edge
// come from different LODs. A T-junction leaves unmatched smaller edges.
static auto Boundary(Indices indices) {
    std::map<std::pair<uint32_t, uint32_t>, int> edges;
    for (size_t i = 0; i < indices.size(); i += 3) {
        for (uint32_t j = 0; j < 3; ++j) {
            const auto a = indices[i + j], b = indices[i + (j + 1) % 3];
            auto key = std::minmax(a, b);
            if (!(edges[key] += a < b ? 1 : -1)) edges.erase(key);
        }
    }
    return edges;
}

static void TestHierarchy(uint32_t gridSize, bool split, size_t minimumLevels) {
    const auto mesh = Grid(gridSize);
    std::vector<uint32_t> indices;
    std::vector<Meshlet> leaves;
    if (split) Require(BuildMeshlets(mesh, indices, leaves), "Grid partition failed");
    else indices = mesh.indices;
    const auto lod = BuildClusterLod(mesh, indices, leaves);
    Require(!lod.groups.empty() && lod.leafParents.size() == std::max<size_t>(1, leaves.size()),
        "Expected a hierarchy over exactly the supplied leaves");
    std::vector<std::vector<uint32_t>> children(lod.groups.size());
    auto append = [](auto& dst, Indices src) { dst.insert(dst.end(), src.begin(), src.end()); };
    const auto leaf = [&](size_t i) -> Indices {
        return split ? Indices(indices).subspan(leaves[i].firstIndex, leaves[i].indexCount) : Indices(indices);
    };
    const auto parent = [&](size_t i) -> Indices {
        const auto& g = lod.groups[i];
        return Indices(lod.indices).subspan(g.firstIndex, g.indexCount);
    };
    for (size_t i = 0; i < lod.leafParents.size(); ++i) {
        const auto p = lod.leafParents[i];
        if (p != Root) append(children.at(p), leaf(i));
    }

    size_t cursor = 0;
    for (size_t i = 0; i < lod.groups.size(); ++i) {
        const auto& g = lod.groups[i];
        Require(g.firstIndex == cursor && g.indexCount && g.indexCount % 3 == 0 &&
            cursor + g.indexCount <= lod.indices.size(), "Malformed parent index range");
        cursor += g.indexCount;
        Require(g.indexCount < children[i].size(), "Parent did not reduce its children");
        Require(g.error > 0.f && std::isfinite(g.error), "Planar parents require a positive error floor");
        if (g.parent != Root) {
            Require(i < g.parent && g.parent < lod.groups.size(), "Invalid or cyclic parent link");
            const auto& p = lod.groups[g.parent];
            Require(p.error > g.error, "Parent error must exceed child error");
            Require(glm::all(glm::lessThanEqual(glm::abs(g.center - p.center) + g.halfExtent, p.halfExtent)),
                "Parent does not enclose the finer selection bounds");
            append(children[g.parent], parent(i));
        }
        for (auto v : children[i]) {
            const auto delta = mesh.positions.at(v) - g.center;
            Require(glm::all(glm::lessThanEqual(glm::abs(delta), g.halfExtent)), "Group bounds clipped source");
        }
        const auto reduced = parent(i);
        for (size_t j = 0; j < reduced.size(); j += 3) {
            const auto a = mesh.positions.at(reduced[j]);
            const auto b = mesh.positions.at(reduced[j + 1]);
            const auto c = mesh.positions.at(reduced[j + 2]);
            Require(glm::cross(b - a, c - a).z > 0, "Degenerate or inverted parent triangle");
        }
        Require(Boundary(children[i]) == Boundary(reduced), "Simplification changed a shared edge");
    }
    Require(cursor == lod.indices.size(), "Unreferenced parent indices");

    // Emulate the shader's independent parent and child decisions on a
    // slanted depth gradient. Compare the merged cut with the full grid.
    const auto outer = Boundary(indices);
    bool mixed = false;
    size_t longest = 0, previous = indices.size();
    for (const float threshold : {0.f, 0.05f, 0.1f, 0.25f, 0.5f, 1.f, 2.f, 4.f, 16.f, 1024.f}) {
        auto fits = [&](uint32_t id) {
            if (id == Root) return false;
            const auto& g = lod.groups[id];
            const float nearest = 3.f + g.center.x - g.halfExtent.x;
            return nearest > 0.f && 540.f * g.error <= nearest * threshold;
        };
        std::vector<uint32_t> cut;
        for (size_t i = 0; i < lod.leafParents.size(); ++i) {
            const auto first = lod.leafParents[i];
            size_t selected = !fits(first), depth = 0;
            if (selected) append(cut, leaf(i));
            for (auto id = first; id != Root; id = lod.groups[id].parent) {
                ++depth;
                selected += fits(id) && !fits(lod.groups[id].parent);
            }
            longest = std::max(longest, depth);
            Require(selected == 1, "An original leaf is missing or covered twice");
        }
        const auto fine = cut.size();
        for (uint32_t i = 0; i < lod.groups.size(); ++i)
            if (fits(i) && !fits(lod.groups[i].parent)) append(cut, parent(i));
        mixed |= fine && cut.size() > fine;
        Require(cut.size() <= previous && Boundary(cut) == outer, "Broken boundary or growing triangle count");
        if (threshold == 0.f) Require(cut == indices, "Zero threshold must preserve the original mesh");
        previous = cut.size();
    }
    Require(longest >= minimumLevels && previous < indices.size(), "Expected more levels of reduction");
    Require(!split || mixed, "The test did not exercise a mixed fine/coarse cut");
    std::printf("PASS %ux%u grid, leaves=%zu groups=%zu levels=%zu triangles=%zu -> %zu\n",
        gridSize, gridSize, lod.leafParents.size(), lod.groups.size(), longest, indices.size() / 3, previous / 3);
}

static void TestFallback() {
    auto mesh = Grid(12);
    auto reject = [&](Indices indices, std::span<const Meshlet> leaves = {}) {
        const auto lod = BuildClusterLod(mesh, indices, leaves);
        Require(lod.groups.empty() && lod.indices.empty() &&
            std::all_of(lod.leafParents.begin(), lod.leafParents.end(), [](uint32_t p) { return p == Root; }),
            "Invalid input created a selectable parent");
    };
    reject({});
    reject(Indices(mesh.indices).subspan(1));
    reject(Indices(mesh.indices).first(3));
    std::array<Meshlet, 2> bad{};
    bad[0].indexCount = 3;
    bad[1].indexCount = uint32_t(mesh.indices.size()) - 3;
    reject(mesh.indices, bad); // Overlap.
    bad[1].firstIndex = 3;
    bad[1].indexCount -= 3;
    reject(mesh.indices, bad); // Missing tail.
    mesh.indices[0] = uint32_t(mesh.positions.size());
    reject(mesh.indices);
    mesh.indices[0] = 0;
    mesh.isSkinned = true;
    reject(mesh.indices);
    mesh.isSkinned = false;
    mesh.texcoords[0].x = std::numeric_limits<float>::quiet_NaN();
    reject(mesh.indices);
    mesh.texcoords[0].x = 0.f;
    mesh.normals.pop_back();
    reject(mesh.indices);
    mesh.normals.emplace_back(0.f, 0.f, 1.f);
    std::fill(mesh.positions.begin(), mesh.positions.end(), glm::vec3(0.f));
    reject(mesh.indices);
    std::puts("PASS malformed ranges, invalid attributes, skinned and degenerate input");
}

static void TestScale() {
    auto m = glm::scale(glm::mat4(1.f), glm::vec3(-3.f, 2.f, -0.25f));
    Require(ClusterLodScale(m) == 3.f, "Reflected nonuniform scale");
    m[1][0] = 4.f;
    m[2][1] = -3.f;
    m[3] = glm::vec4(600.f, -500.f, 400.f, 1.f);
    const auto upper = ClusterLodScale(m);
    Require(std::isfinite(upper), "Invalid shear scale");
    for (int x = -5; x <= 5; ++x) for (int y = -5; y <= 5; ++y) for (int z = -5; z <= 5; ++z) {
        const glm::vec3 v(x, y, z);
        Require(glm::length(glm::mat3(m) * v) <= upper * glm::length(v), "Shear underestimated error");
    }
    std::puts("PASS conservative scale for negative, nonuniform and sheared transforms");
}

static void TestCache() {
    namespace fs = std::filesystem;
    const auto cwd = fs::current_path();
    const auto tmp = fs::temp_directory_path() / ("cluster-lod-" + std::to_string(std::random_device{}()));
    Require(fs::create_directory(tmp), "Could not create isolated test directory");
    fs::current_path(tmp);

    auto large = Grid(96), small = Grid(16);
    std::vector<uint32_t> ordered, empty;
    std::vector<Meshlet> leaves, none;
    Require(BuildMeshlets(large, ordered, leaves), "Cache test partition failed");
    auto a = BuildClusterLod(large, ordered, leaves), b = BuildClusterLod(small, small.indices);
    std::vector<ClusterLodCacheEntry> queue{
        {&large, true, &ordered, &leaves, &a}, {&small, false, &empty, &none, &b}};
    const auto key = ClusterLodCacheKey(queue);
    auto changed = [&] { Require(ClusterLodCacheKey(queue) != key, "Cache failed to detect a source change"); };
    small.positions.front().x = 1; changed(); small.positions.front().x = 0;
    small.normals.front().z = 0; changed(); small.normals.front().z = 1;
    small.texcoords.front().y = 1; changed(); small.texcoords.front().y = 0;
    small.indices.front() = 1; changed(); small.indices.front() = 0;
    large.materialIndex = 1; changed(); large.materialIndex = 0;
    small.isSkinned = true; changed(); small.isSkinned = false;
    queue[0].split = false; changed(); queue[0].split = true;
    std::swap(queue[0], queue[1]); changed(); std::swap(queue[0], queue[1]);
    Require(ClusterLodCacheKey(queue) == key && !LoadClusterLodCache(key, queue), "Cold miss expected");
    Require(SaveClusterLodCache(key, queue), "Cache write failed");
    const fs::path dir = "Intermediate/ClusterLodCache";
    const auto path = dir / (std::to_string(key) + ".clod");
    std::ifstream file(path, std::ios::binary);
    const std::vector<char> data(std::istreambuf_iterator<char>(file), {});
    file.close();
    Require(!data.empty(), "Missing test cache");
    ++leaves[0].firstIndex;
    Require(!SaveClusterLodCache(key, queue), "Invalid data replaced a good cache");
    --leaves[0].firstIndex;
    auto root = *std::min_element(a.leafParents.begin(), a.leafParents.end());
    Require(root < a.groups.size(), "Missing test subtree");
    while (a.groups[root].parent != ClusterLod::Root) root = a.groups[root].parent;
    auto valid = a;
    for (int i = 0; i < 3; ++i) {
        const auto parent = uint32_t(a.groups.size());
        a.groups[root].parent = parent;
        const auto child = a.groups[root];
        a.groups.push_back({child.center, child.halfExtent, uint32_t(a.indices.size()),
            child.indexCount - 3, child.error + 1});
        a.indices.resize(a.indices.size() + child.indexCount - 3);
        root = parent;
    }
    Require(!SaveClusterLodCache(key, queue), "Cache accepted a chain deeper than the GPU can walk");
    a = std::move(valid);
    const auto originalIndices = std::move(ordered);
    const auto originalLeaves = std::move(leaves);
    const auto originalA = std::move(a), originalB = std::move(b);
    Require(LoadClusterLodCache(key, queue), "Good cache did not survive a failed write");
    auto same = []<class T>(const std::vector<T>& x, const std::vector<T>& y) {
        return x.size() == y.size() && (x.empty() || !std::memcmp(x.data(), y.data(), x.size() * sizeof(T)));
    };
    auto sameLod = [&](const ClusterLod& x, const ClusterLod& y) {
        return x.indices == y.indices && x.leafParents == y.leafParents && same(x.groups, y.groups);
    };
    Require(ordered == originalIndices && same(leaves, originalLeaves) && empty.empty() && none.empty() &&
        sameLod(a, originalA) && sameLod(b, originalB), "Cached meshlet or compact hierarchy changed");

    // Recompute checksums to test validation independently of accidental bit rot.
    constexpr size_t header = 5 * sizeof(uint64_t);
    const auto leafData = header + 8 + ordered.size() * 4;
    const auto parentData = leafData + leaves.size() * sizeof(Meshlet) + 4;
    const auto groups = parentData + a.leafParents.size() * 4 + 4;
    auto reject = [&](size_t offset, uint32_t value, bool rehash = true, size_t truncate = 0) {
        auto bytes = data;
        std::memcpy(bytes.data() + offset, &value, sizeof(value));
        if (rehash) {
            const auto checksum = XXH64(bytes.data() + header, bytes.size() - header, 0);
            std::memcpy(bytes.data() + header - sizeof(checksum), &checksum, sizeof(checksum));
        }
        std::ofstream(path, std::ios::binary).write(bytes.data(), bytes.size() - truncate);
        Require(!LoadClusterLodCache(key, queue), "Damaged cache accepted");
        Require(ordered.empty() && leaves.empty() && a.groups.empty() && b.indices.empty(), "Partial cache leaked");
    };
    reject(header + 4, originalIndices[0] ^ 1, false); // Valid vertex, wrong checksum.
    reject(8, 0); // Old version.
    reject(header, UINT32_MAX);
    reject(header + 4, uint32_t(large.positions.size()));
    reject(leafData + offsetof(Meshlet, firstIndex), 3);
    reject(parentData, uint32_t(originalA.groups.size()));
    reject(groups + offsetof(ClusterLod::Group, parent), 0);
    reject(groups + offsetof(ClusterLod::Group, error), 0x7fc00000);
    reject(data.size() - 4, UINT32_MAX);
    reject(data.size() - 4, 0, true, 1);
    ordered = originalIndices;
    leaves = originalLeaves;
    a = originalA;
    b = originalB;
    Require(SaveClusterLodCache(key, queue) && LoadClusterLodCache(key, queue), "Cache repair failed");
    fs::remove(path);
    Require(fs::is_empty(dir), "Temporary file left after failed write");
    fs::remove(dir);
    fs::remove(dir.parent_path());
    fs::current_path(cwd);
    fs::remove(tmp);
    std::puts("PASS scene cache key, round trip, atomic replacement, corruption rejection and recovery");
}

int main() try {
    TestHierarchy(96, true, 2);
    TestHierarchy(16, false, 2);
    // A later attempt to simplify this patch may produce collinear faces.
    // The last valid cut must still be available, with its full boundary.
    TestHierarchy(24, false, 1);
    TestFallback();
    TestScale();
    TestCache();
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "FAIL %s\n", e.what());
    return 1;
}
