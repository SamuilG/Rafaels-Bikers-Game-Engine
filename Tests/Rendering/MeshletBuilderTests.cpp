#include "Runtime/Scene/MeshletBuilder.hpp"
#include <chrono>
#include <cstdio>
#include <stdexcept>

using namespace engine;

static void Require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

static auto Triangles(const std::vector<uint32_t>& indices) {
    std::vector<std::array<uint32_t, 3>> triangles;
    for (size_t i = 0; i < indices.size(); i += 3)
        triangles.push_back({indices[i], indices[i + 1], indices[i + 2]});
    std::sort(triangles.begin(), triangles.end());
    return triangles;
}

static std::vector<Meshlet> Verify(const EngineMesh& mesh) {
    std::vector<uint32_t> indices;
    std::vector<Meshlet> clusters;
    MeshletTopology topology;
    Require(BuildMeshlets(mesh, indices, clusters, &topology), "Failed to partition a valid mesh");
    Require(indices.size() == mesh.indices.size() && Triangles(indices) == Triangles(mesh.indices),
        "Missing or duplicated triangles, or altered winding");
    Require(topology.indices.size() == indices.size(), "Incomplete local triangle stream");
    uint32_t cursor = 0, vertexOffset = 0;
    for (const auto& m : clusters) {
        Require(m.firstIndex == cursor && m.firstVertex == vertexOffset && m.materialIndex == mesh.materialIndex,
            "Meshlet ranges or material changed");
        Require(m.indexCount > 0 && m.indexCount <= 3 * 126 && m.indexCount % 3 == 0 &&
            cursor + m.indexCount <= indices.size(), "Meshlet index limit exceeded");
        Require(m.vertexCount > 0 && m.vertexCount <= 64 &&
            vertexOffset + m.vertexCount <= topology.vertices.size(), "Meshlet vertex limit exceeded");
        std::vector<uint32_t> unique;
        for (uint32_t i = cursor; i < cursor + m.indexCount; ++i) {
            const uint32_t local = topology.indices[i];
            Require(local < m.vertexCount && indices[i] == topology.vertices[vertexOffset + local],
                "Local index did not rebuild the source vertex");
            unique.push_back(indices[i]);
            const auto p = mesh.positions[indices[i]];
            const glm::dvec3 delta = glm::dvec3(p) - glm::dvec3(m.center);
            Require(glm::all(glm::lessThanEqual(m.center - m.halfExtent, p)) &&
                glm::all(glm::lessThanEqual(p, m.center + m.halfExtent)) &&
                glm::all(glm::lessThanEqual(glm::abs(delta), glm::dvec3(m.halfExtent))) &&
                glm::length(delta) <= m.radius, "Meshlet bounds clipped a vertex");
        }
        std::sort(unique.begin(), unique.end());
        Require(std::unique(unique.begin(), unique.end()) - unique.begin() == m.vertexCount,
            "Meshlet vertex count was not unique");
        if (m.coneCutoff != -1.f) {
            Require(m.coneCutoff > 0.f && std::abs(glm::length(m.coneAxis) - 1.f) < 1e-5f,
                "Non-unit or unbounded normal cone");
            for (uint32_t i = cursor; i < cursor + m.indexCount; i += 3) {
                const glm::dvec3 a = mesh.positions[indices[i]];
                const glm::dvec3 b = mesh.positions[indices[i + 1]];
                const glm::dvec3 c = mesh.positions[indices[i + 2]];
                const auto normal = glm::normalize(glm::cross(b - a, c - a));
                Require(glm::dot(glm::dvec3(m.coneAxis), normal) >= m.coneCutoff, "Cone clipped a face");
            }
        }
        cursor += m.indexCount;
        vertexOffset += m.vertexCount;
    }
    Require(cursor == indices.size() && vertexOffset == topology.vertices.size(), "Unclaimed geometry");

    EngineMesh copy = mesh;
    std::vector<Meshlet> other;
    Require(BuildMeshlets(copy, copy.indices, other) && indices == copy.indices && other.size() == clusters.size(),
        "In-place indexed build disagrees with local triangle build");
    for (size_t i = 0; i < other.size(); ++i) {
        const auto& a = clusters[i];
        const auto& b = other[i];
        Require(a.center == b.center && a.halfExtent == b.halfExtent && a.radius == b.radius &&
            a.coneAxis == b.coneAxis && a.coneCutoff == b.coneCutoff && a.firstIndex == b.firstIndex &&
            a.indexCount == b.indexCount && a.firstVertex == b.firstVertex && a.vertexCount == b.vertexCount,
            "Meshlet build was not deterministic");
    }
    return clusters;
}

static void TestLimitsAndBounds() {
    EngineMesh mesh;
    mesh.materialIndex = 19;
    mesh.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    mesh.normals.assign(3, {0, 0, -1}); // Ignore shading normals.
    for (int i = 0; i < 127; ++i) mesh.indices.insert(mesh.indices.end(), {0, 1, 2});
    const auto clusters = Verify(mesh);
    Require(clusters.size() == 2 && clusters[0].indexCount == 3 * 126 && clusters[1].indexCount == 3,
        "Expected a full 126-triangle meshlet");
    Require(clusters[0].coneAxis.z > 0.999f && clusters[0].coneCutoff > 0.999f,
        "Flat faces should have a tight geometric cone");

    mesh.indices = {0, 1, 2, 0, 2, 1};
    Require(Verify(mesh)[0].coneCutoff == -1.f, "Opposing normals cannot safely reject faces");
    mesh.indices = {0, 1, 2, 0, 0, 0};
    Require(Verify(mesh)[0].coneCutoff == -1.f, "Degenerate triangle should disable the cone");
    mesh.positions = {{16777216.f, 0, 0}, {16777218.f, 0, 0}, {16777216.f, 1, 0}};
    Verify(mesh); // Center rounds to a boundary at this magnitude.
    mesh.positions = {{-0.001f, 0, 0}, {1e20f, 0, 0}, {0, 1, 0}};
    Verify(mesh); // Reconstructing corners must retain the small negative endpoint.
    mesh.positions.assign(65, {3, 4, 5});
    mesh.indices.clear();
    for (uint32_t i = 0; i < 65; ++i) mesh.indices.insert(mesh.indices.end(), {i, i, i});
    const auto points = Verify(mesh);
    Require(points.size() == 2 && points[0].vertexCount == 64 && points[1].vertexCount == 1,
        "Repeated corners must consume a single local vertex");
}

static void TestSpatialOrder() {
    EngineMesh mesh;
    for (int i = 0; i < 42; ++i) {
        const float x = (i % 2 == 0 ? -500.f : 500.f) + i * 0.1f;
        const auto base = uint32_t(mesh.positions.size());
        mesh.positions.insert(mesh.positions.end(), {{x, 0, 0}, {x, 1, 0}, {x, 0, 1}});
        mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2});
    }
    auto islands = Verify(mesh);
    Require(islands.size() == 2 && islands[0].halfExtent.x < 3 && islands[1].halfExtent.x < 3,
        "Interleaved islands should be partitioned spatially");
}

static void TestInvalidInput() {
    const auto reject = [](const EngineMesh& mesh) {
        MeshletTopology topology{{0}, {0}};
        std::vector<uint32_t> indices{0};
        std::vector<Meshlet> clusters(1);
        Require(!BuildMeshlets(mesh, indices, clusters, &topology) && indices.empty() &&
            clusters.empty() && topology.vertices.empty() && topology.indices.empty(),
            "Malformed input leaked a partial draw or stale topology");
    };
    EngineMesh mesh;
    reject(mesh);
    mesh.indices = {0, 1, 2};
    reject(mesh);
    mesh.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    mesh.indices.push_back(3);
    reject(mesh);
    mesh.indices = {0, 1, 3};
    reject(mesh);
    mesh.indices = {0, 1, 2};
    mesh.positions[2].x = std::numeric_limits<float>::quiet_NaN();
    reject(mesh);
    mesh.positions[2].x = std::numeric_limits<float>::infinity();
    reject(mesh);
    mesh.positions[1] = glm::vec3((std::numeric_limits<float>::max)());
    mesh.positions[2] = -mesh.positions[1];
    reject(mesh);
}

static EngineMesh Grid(uint32_t width) {
    EngineMesh mesh;
    mesh.positions.reserve(width * width);
    mesh.indices.reserve((width - 1) * (width - 1) * 6);
    for (uint32_t y = 0; y < width; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            mesh.positions.emplace_back(float(x), float(y), float(x % 5 + y % 7) / 8);
            const uint32_t v = y * width + x;
            if (x && y) mesh.indices.insert(mesh.indices.end(),
                {v - width - 1, v - width, v, v - width - 1, v, v - 1});
        }
    }
    return mesh;
}

int main() try {
    TestInvalidInput();
    TestLimitsAndBounds();
    TestSpatialOrder();
    Verify(Grid(65));
    const auto mesh = Grid(725);
    std::vector<uint32_t> indices;
    std::vector<Meshlet> clusters;
    const auto start = std::chrono::steady_clock::now();
    Require(BuildMeshlets(mesh, indices, clusters), "Large mesh build failed");
    const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start);
    Require(indices.size() == mesh.indices.size() && !clusters.empty(), "Incomplete large mesh");
    std::printf("Meshlet regressions passed. Grid of %zu triangles produced %zu meshlets in %.1f ms.\n",
        mesh.indices.size() / 3, clusters.size(), ms.count());
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "Meshlet regression failed. %s\n", e.what());
    return 1;
}
