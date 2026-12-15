#include "HlodCache.hpp"

#define XXH_STATIC_LINKING_ONLY
#include <ThirdParty/zstd/src/common/xxhash.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <random>
#include <stdexcept>
#include <type_traits>

namespace engine {
namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

// Local derived data only. The native-endian signature rejects incompatible
// byte order. No STL object, padded struct, entity ID or GPU handle goes to disk.
constexpr uint64_t Magic = 0x444f4c4852455453ull; // STERHLOD
constexpr uint64_t FormatVersion = 1;
constexpr uint64_t MaxFileSize = kHlodGeometryBudget + (64ull << 20);
using Header = std::array<uint64_t, 4>; // magic, format, source, payload checksum
static_assert(sizeof(glm::vec3) == 12 && sizeof(glm::vec2) == 8 && sizeof(glm::mat4) == 64);

void Check(bool ok) {
    if (!ok) throw std::runtime_error("Invalid HLOD cache");
}

struct Hash {
    XXH64_state_t state{};
    Hash() { XXH64_reset(&state, 0); }
    void Add(const void* bytes, size_t size) {
        if (size) XXH64_update(&state, bytes, size);
    }
    template<class T> void Add(const T& value) {
        static_assert(std::is_trivially_copyable_v<T>);
        Add(&value, sizeof(T));
    }
    template<class T> void Add(const std::vector<T>& values) {
        Add(uint64_t(values.size()));
        Add(values.data(), values.size() * sizeof(T));
    }
    uint64_t Finish() const { return XXH64_digest(&state); }
};

struct Progress {
    void (*poll)();
    Clock::time_point last = Clock::now();
    void Tick() {
        if (poll && Clock::now() - last >= std::chrono::milliseconds(50)) {
            poll();
            last = Clock::now();
        }
    }
};

// Hash the exact geometry inputs already in memory. This covers external
// glTF buffers and edits that preserve file length and modification time,
// without rereading a large GLB or hashing decoded texture pixels.
uint64_t Fingerprint(const EngineModel& model, const fs::path& source, uint64_t pathHash, Progress& progress) {
    Hash hash;
    hash.Add(kHlodBuildVersion);
    hash.Add(pathHash);
    hash.Add(fs::file_size(source));
    hash.Add(fs::last_write_time(source).time_since_epoch().count());
    hash.Add(uint64_t(model.materials.size()));
    for (const auto& mat : model.materials) {
        hash.Add(mat.RequiresBlending());
        hash.Add(mat.alphaMaskTexture);
    }
    hash.Add(uint64_t(model.meshes.size()));
    for (const auto& mesh : model.meshes) {
        hash.Add(mesh.materialIndex);
        hash.Add(mesh.isSkinned);
        hash.Add(mesh.localAabbMin);
        hash.Add(mesh.localAabbMax);
        hash.Add(mesh.positions);
        hash.Add(mesh.normals);
        hash.Add(mesh.texcoords);
        hash.Add(mesh.indices);
        progress.Tick();
    }
    hash.Add(uint64_t(model.scenes.size()));
    for (const auto& part : model.scenes) {
        hash.Add(part.meshIndex);
        hash.Add(part.transform);
        hash.Add(part.skinIndex);
    }
    return hash.Finish();
}

// Stream directly into the final vectors. A Leeds cache is hundreds of MiB,
// so holding a second copy of the serialized payload would raise peak memory.
struct Reader {
    std::ifstream& file;
    uint64_t remaining;
    Hash hash;
    void Bytes(void* data, size_t bytes) {
        Check(bytes <= remaining);
        if (bytes) file.read(static_cast<char*>(data), bytes);
        remaining -= bytes;
        hash.Add(data, bytes);
    }
    template<class T> void Count(std::vector<T>& v, size_t maxCount, size_t minBytes) {
        uint32_t n;
        Bytes(&n, sizeof(n));
        Check(n <= maxCount && n <= remaining / minBytes);
        v.resize(n);
    }
};

struct Writer {
    std::ofstream& file;
    uint64_t remaining = MaxFileSize - sizeof(Header);
    Hash hash;
    void Bytes(const void* data, size_t bytes) {
        Check(bytes <= remaining);
        if (bytes) file.write(static_cast<const char*>(data), bytes);
        remaining -= bytes;
        hash.Add(data, bytes);
    }
    template<class T> void Count(const std::vector<T>& v, size_t maxCount, size_t) {
        Check(v.size() <= maxCount && v.size() <= UINT32_MAX);
        const auto n = uint32_t(v.size());
        Bytes(&n, sizeof(n));
    }
};

template<class IO>
void Payload(IO& io, HlodData& tree, std::vector<EngineMesh>& meshes, size_t parts, Progress& progress) {
    auto scalar = [&](auto& value) {
        static_assert(std::is_trivially_copyable_v<std::remove_reference_t<decltype(value)>>);
        io.Bytes(&value, sizeof(value));
    };
    auto array = [&]<class T>(std::vector<T>& v, size_t limit) {
        static_assert(std::is_trivially_copyable_v<T>);
        io.Count(v, limit, sizeof(T));
        io.Bytes(v.data(), v.size() * sizeof(T));
    };
    auto bounds = [&](RenderBounds& box) {
        scalar(box.center);
        scalar(box.halfExtent);
    };
    io.Count(tree.cells, std::min<size_t>(parts * 2, 1u << 20), 40);
    array(tree.roots, tree.cells.size());
    size_t partBudget = parts * 2;
    size_t meshCount = 0;
    for (auto& cell : tree.cells) {
        bounds(cell.bounds);
        scalar(cell.error);
        array(cell.parts, std::min(parts, partBudget));
        partBudget -= cell.parts.size();
        array(cell.children, 4);
        io.Count(cell.proxies, (1u << 20) - meshCount, 32);
        meshCount += cell.proxies.size();
        for (auto& proxy : cell.proxies) {
            scalar(proxy.meshIndex);
            scalar(proxy.materialIndex);
            bounds(proxy.bounds);
        }
    }
    io.Count(meshes, meshCount, 44);
    Check(meshes.size() == meshCount);
    size_t budget = kHlodGeometryBudget;
    for (auto& mesh : meshes) {
        scalar(mesh.materialIndex);
        scalar(mesh.localAabbMin);
        scalar(mesh.localAabbMax);
        constexpr size_t stride = 2 * sizeof(glm::vec3) + sizeof(glm::vec2);
        array(mesh.positions, budget / stride);
        budget -= stride * mesh.positions.size();
        array(mesh.normals, mesh.positions.size());
        array(mesh.texcoords, mesh.positions.size());
        array(mesh.indices, budget / sizeof(uint32_t));
        budget -= sizeof(uint32_t) * mesh.indices.size();
        progress.Tick();
    }
}

bool Valid(const RenderBounds& box) {
    for (int axis = 0; axis < 3; ++axis)
        if (!std::isfinite(box.center[axis]) || !std::isfinite(box.halfExtent[axis]) ||
            box.halfExtent[axis] < 0.f) return false;
    return true;
}

// HlodSelection relies on non-overlapping roots, child-first ordering and
// exact part coverage. Check them before returning any data to the renderer.
void Validate(const EngineModel& model, const HlodData& tree, const std::vector<EngineMesh>& meshes) {
    std::vector<uint8_t> visited(tree.cells.size()), used(meshes.size());
    std::vector<uint8_t> covered(model.scenes.size());
    for (auto root : tree.roots) {
        Check(root < tree.cells.size() && !visited[root]++);
        for (auto part : tree.cells[root].parts)
            Check(part < covered.size() && !covered[part]++);
    }
    for (size_t i = 0; i < tree.cells.size(); ++i) {
        const auto& cell = tree.cells[i];
        Check(Valid(cell.bounds) && std::isfinite(cell.error) && cell.error >= 0 &&
            !cell.parts.empty() && !cell.proxies.empty());
        if (cell.error == 0) Check(cell.parts.size() == 1 && cell.children.empty());
        size_t offset = 0;
        for (auto child : cell.children) {
            Check(child < i && !visited[child]++);
            const auto& leaf = tree.cells[child];
            Check(leaf.children.empty() && leaf.error > 0 && leaf.parts.size() <= cell.parts.size() - offset);
            Check(std::equal(leaf.parts.begin(), leaf.parts.end(), cell.parts.begin() + offset));
            offset += leaf.parts.size();
        }
        if (!cell.children.empty()) Check(offset == cell.parts.size());
        for (const auto& proxy : cell.proxies) {
            Check(proxy.meshIndex < meshes.size() && !used[proxy.meshIndex]++ &&
                proxy.materialIndex < model.materials.size() && Valid(proxy.bounds));
            const auto& mesh = meshes[proxy.meshIndex];
            Check(mesh.materialIndex == proxy.materialIndex && !mesh.positions.empty() &&
                mesh.normals.size() == mesh.positions.size() && mesh.texcoords.size() == mesh.positions.size() &&
                !mesh.indices.empty() && mesh.indices.size() % 3 == 0 &&
                glm::all(glm::lessThanEqual(mesh.localAabbMin, mesh.localAabbMax)));
            for (auto index : mesh.indices) Check(index < mesh.positions.size());
        }
    }
    Check(std::find(visited.begin(), visited.end(), 0) == visited.end());
}

bool Read(const fs::path& file, uint64_t fingerprint, const EngineModel& model, HlodData& tree,
    std::vector<EngineMesh>& meshes, Progress& progress) {
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    if (!input) return false;
    input.exceptions(std::ios::badbit | std::ios::failbit);
    const auto bytes = uint64_t(input.tellg());
    if (bytes < sizeof(Header) || bytes > MaxFileSize) return false;
    input.seekg(0);
    Header header;
    input.read(reinterpret_cast<char*>(header.data()), sizeof(header));
    if (header[0] != Magic || header[1] != FormatVersion || header[2] != fingerprint) return false;
    Reader reader{input, bytes - sizeof(Header)};
    Payload(reader, tree, meshes, model.scenes.size(), progress);
    Check(reader.remaining == 0 && reader.hash.Finish() == header[3]);
    Validate(model, tree, meshes);
    return true;
}

void Write(const fs::path& file, uint64_t fingerprint, HlodData& tree,
    std::vector<EngineMesh>& meshes, size_t parts, Progress& progress) {
    fs::create_directories(file.parent_path());
    auto temp = file;
    temp += "." + std::to_string(Clock::now().time_since_epoch().count()) +
        "." + std::to_string(std::random_device{}()) + ".tmp";
    std::ofstream output(temp, std::ios::binary | std::ios::noreplace);
    output.exceptions(std::ios::badbit | std::ios::failbit);
    try {
        Header header{Magic, FormatVersion, fingerprint, 0};
        output.write(reinterpret_cast<const char*>(header.data()), sizeof(header));
        Writer writer{output};
        Payload(writer, tree, meshes, parts, progress);
        header[3] = writer.hash.Finish();
        output.seekp(0);
        output.write(reinterpret_cast<const char*>(header.data()), sizeof(header));
        output.close();
        // Same-directory rename publishes a complete cache, even with two
        // editors open. Never truncate the last good entry on a failed save.
        fs::rename(temp, file);
    } catch (...) {
        output.exceptions(std::ios::goodbit);
        if (output.is_open()) output.close();
        std::error_code ignored;
        fs::remove(temp, ignored);
        throw;
    }
}
} // namespace

HlodData LoadOrBuildHlod(const EngineModel& model, std::vector<EngineMesh>& proxies,
    const fs::path& source, const fs::path& directory, HlodCacheStatus& status, void (*poll)()) {
    status = HlodCacheStatus::Bypassed;
    const auto start = Clock::now();
    Progress progress{poll};
    fs::path file;
    uint64_t fingerprint = 0;
    HlodData tree;
    proxies.clear();
    if (!source.empty() && !directory.empty()) {
        try {
            auto path = fs::weakly_canonical(source).generic_u8string();
#ifdef _WIN32
            for (auto& c : path) if (c >= u8'A' && c <= u8'Z') c += u8'a' - u8'A';
#endif
            const auto pathHash = XXH64(path.data(), path.size(), 0);
            fingerprint = Fingerprint(model, source, pathHash, progress);
            file = directory / (std::to_string(pathHash) + ".hlod");
            if (Read(file, fingerprint, model, tree, proxies, progress))
                status = HlodCacheStatus::Hit;
        } catch (const std::exception& error) {
            std::fprintf(stderr, "[HLOD] Cache read failed, rebuilding: %s\n", error.what());
            tree = {};
            proxies.clear();
        }
    }
    const auto lookup = Clock::now();
    auto built = lookup;
    if (status != HlodCacheStatus::Hit) {
        tree = BuildHlod(model, proxies, poll);
        built = Clock::now();
        if (!file.empty()) {
            try {
                Write(file, fingerprint, tree, proxies, model.scenes.size(), progress);
                status = HlodCacheStatus::Stored;
            } catch (const std::exception& error) {
                std::fprintf(stderr, "[HLOD] Cache write failed, using generated meshes: %s\n", error.what());
            }
        }
    }
    const auto end = Clock::now();
    auto ms = [](auto d) { return std::chrono::duration<double, std::milli>(d).count(); };
    std::fprintf(stdout, "[HLOD] %s proxies=%zu lookup_ms=%.3f build_ms=%.3f write_ms=%.3f total_ms=%.3f\n",
        status == HlodCacheStatus::Hit ? "hit" : status == HlodCacheStatus::Stored ? "built" : "uncached",
        proxies.size(), ms(lookup - start), ms(built - lookup), ms(end - built), ms(end - start));
    return tree;
}
} // namespace engine
