#include "Runtime/Scene/HlodCache.hpp"
#include <ThirdParty/zstd/src/common/xxhash.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace engine;

static void Require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

static EngineModel Fixture() {
    EngineModel model;
    model.materials.resize(2);
    model.meshes.resize(2);
    auto& grid = model.meshes[0];
    constexpr uint32_t n = 65;
    for (uint32_t y = 0; y < n; ++y) for (uint32_t x = 0; x < n; ++x) {
        grid.positions.emplace_back(x / 16.f, y / 16.f, 0);
        grid.normals.emplace_back(0, 0, 1);
        grid.texcoords.emplace_back(x / 64.f, y / 64.f);
        const auto i = y * n + x;
        if (x && y) grid.indices.insert(grid.indices.end(), {i-n-1, i-n, i, i-n-1, i, i-1});
    }
    grid.localAabbMax = {4, 4, 0};
    model.meshes[1] = grid;
    model.meshes[1].materialIndex = 1;
    model.scenes = {{0, glm::mat4(1), "left"},
        {1, glm::translate(glm::mat4(1), glm::vec3(10, 0, 0)), "trim"},
        {0, glm::translate(glm::mat4(1), glm::vec3(42, 0, 0)), "right"}};
    return model;
}

static bool Same(RenderBounds a, RenderBounds b) {
    return a.center == b.center && a.halfExtent == b.halfExtent;
}

// Compare every result with a fresh build, including hits and recovery paths.
static void Check(const EngineModel& model, const fs::path& source,
    HlodCacheStatus expected, const fs::path& cache = "cache") {
    std::vector<EngineMesh> meshes, reference;
    auto status = HlodCacheStatus::Bypassed;
    const auto tree = LoadOrBuildHlod(model, meshes, source, cache, status);
    Require(status == expected, "Unexpected disk cache status");
    const auto original = BuildHlod(model, reference);
    Require(!reference.empty() && meshes.size() == reference.size() &&
        tree.roots == original.roots && tree.cells.size() == original.cells.size(), "Invalid HLOD tree");
    for (size_t i = 0; i < tree.cells.size(); ++i) {
        const auto& a = tree.cells[i];
        const auto& b = original.cells[i];
        Require(Same(a.bounds, b.bounds) && a.error == b.error && a.parts == b.parts &&
            a.children == b.children && a.proxies.size() == b.proxies.size(), "Invalid HLOD cell");
        for (size_t j = 0; j < a.proxies.size(); ++j) {
            const auto& x = a.proxies[j];
            const auto& y = b.proxies[j];
            Require(x.meshIndex == y.meshIndex && x.materialIndex == y.materialIndex &&
                Same(x.bounds, y.bounds), "Invalid HLOD mesh reference");
        }
    }
    for (size_t i = 0; i < meshes.size(); ++i) {
        const auto& a = meshes[i];
        const auto& b = reference[i];
        Require(a.materialIndex == b.materialIndex && a.positions == b.positions && a.normals == b.normals &&
            a.texcoords == b.texcoords && a.indices == b.indices && a.localAabbMin == b.localAabbMin &&
            a.localAabbMax == b.localAabbMax && !a.isSkinned && a.jointIndices.empty() && a.jointWeights.empty(),
            "Cached proxy differs from freshly built geometry");
    }
}

static std::vector<fs::path> CacheFiles() {
    std::vector<fs::path> files;
    for (const auto& item : fs::directory_iterator("cache"))
        if (item.path().extension() == ".hlod") files.push_back(item.path());
    return files;
}

int main() try {
    using enum HlodCacheStatus;
    auto model = Fixture();
    const fs::path source = u8"街区 A/mesh.glb";
    fs::create_directory(source.parent_path());
    std::ofstream(source) << "decoded mesh fixture";
    auto rebuild = [&] { Check(model, source, Stored); Check(model, source, Hit); };
    rebuild();
    auto files = CacheFiles();
    Require(files.size() == 1, "Expected one disk cache file");
    const auto& file = files.front();
    fs::last_write_time(file, fs::last_write_time(file) - std::chrono::hours(1));
    const auto stamp = fs::last_write_time(file);
    Check(model, fs::absolute(source), Hit);
    Require(fs::last_write_time(file) == stamp, "A cache hit rewrote the file");
    std::puts("PASS first write, canonical Unicode path, read-only hit and exact proxy data");

    fs::last_write_time(source, fs::last_write_time(source) + std::chrono::seconds(5));
    rebuild();
    // Simulate an external buffer edit with unchanged primary file size and timestamp.
    model.meshes[0].positions[1].x += 0.01f;
    rebuild();
    model.meshes[0].texcoords.front().x += 0.25f;
    rebuild();
    model.scenes[0].transform[3].z += 2.f;
    rebuild();
    model.materials[1].alphaBlend = true;
    rebuild();
    Require(CacheFiles() == files, "A replaced model left obsolete cache files behind");
    std::puts("PASS source timestamp, decoded geometry, UVs, transform and material invalidation");

    fs::resize_file(file, fs::file_size(file) / 2);
    rebuild();
    {
        std::fstream data(file, std::ios::binary | std::ios::in | std::ios::out);
        data.seekg(-1, std::ios::end);
        const int byte = data.get();
        data.seekp(-1, std::ios::end);
        data.put(char(byte ^ 1));
    }
    rebuild();
    {
        std::fstream data(file, std::ios::binary | std::ios::in | std::ios::out);
        data.seekp(8); // uint64_t version follows the eight-byte magic.
        const uint64_t obsolete = UINT64_MAX;
        data.write(reinterpret_cast<const char*>(&obsolete), sizeof(obsolete));
    }
    rebuild();
    {
        // Exercise structural validation independently of the checksum. The
        // final uint32_t of the payload is the last proxy's last vertex index.
        constexpr size_t header = 4 * sizeof(uint64_t);
        std::vector<char> payload(fs::file_size(file) - header);
        std::fstream data(file, std::ios::binary | std::ios::in | std::ios::out);
        data.seekg(header);
        data.read(payload.data(), payload.size());
        Require(payload.size() >= sizeof(uint32_t) && data.good(), "Missing serialized mesh data");
        std::fill_n(payload.rbegin(), sizeof(uint32_t), char(0xff));
        const auto checksum = XXH64(payload.data(), payload.size(), 0);
        data.seekp(header - sizeof(checksum));
        data.write(reinterpret_cast<const char*>(&checksum), sizeof(checksum));
        data.write(payload.data(), payload.size());
    }
    rebuild();
    std::puts("PASS recovery after truncation, payload corruption, incompatible version and invalid index");

    const fs::path other = "B/mesh.glb";
    fs::create_directory(other.parent_path());
    fs::copy_file(source, other);
    fs::last_write_time(other, fs::last_write_time(source));
    Check(model, other, Stored);
    Check(model, source, Hit);
    Require(CacheFiles().size() == 2, "Same-named models should have separate entries");
    std::ofstream("blocked") << "not a directory";
    Check(model, source, Bypassed, "blocked/cache");
    Require(fs::is_regular_file("blocked"), "Failed write replaced the blocking file");
    std::puts("PASS same-name isolation and fallback when the cache directory cannot be created");
} catch (const std::exception& e) {
    std::fprintf(stderr, "HLOD disk cache regression failed: %s\n", e.what());
    return 1;
}
