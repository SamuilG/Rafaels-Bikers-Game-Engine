#include "Runtime/UI/EditorMeshPicking.hpp"
#include <iostream>

using namespace engine::editor_mesh_picking;

int main() {
    int failures = 0;
    const auto check = [&](bool ok, const char* name) {
        if (!ok) { ++failures; std::cerr << "FAIL: " << name << '\n'; }
    };
    const glm::vec3 vertices[] = {{-1,-1,0}, {1,-1,0}, {0,1,0}};
    const std::uint32_t indices[] = {0,1,99, 0,0,0, 2,1,0, 0,1};
    const glm::vec3 lo(-1,-1,0), hi(1,1,0);
    const Ray ray{{3,0,0}, {0,0,-1}};
    glm::mat4 farMesh(1.0f);
    farMesh[3] = {3,0,-9,1};
    farMesh[2].z = 100;
    glm::mat4 nearMesh(1.0f);
    nearMesh[0] = {0,-2,0,0};
    nearMesh[1] = {-3,0,0,0};
    nearMesh[2].z = 0.125f;
    nearMesh[3] = {3,0,-2,1};
    double t = 100;
    check(PickCloser(ray, farMesh, lo, hi, vertices, {}, t) && std::abs(t-9) < 1e-9, "unindexed positive scale");
    check(PickCloser(ray, nearMesh, lo, hi, vertices, indices, t) && t == 2, "mirrored rotated backface after bad indices");
    check(!PickCloser(ray, farMesh, lo, hi, vertices, {}, t) && t == 2, "farther mesh cannot replace nearer");
    t = 100;
    check(!PickCloser({{0.3,-1.8,0},ray.direction}, nearMesh, lo, hi, vertices, {}, t), "inside box outside triangle");
    check(!PickCloser({ray.origin,-ray.direction}, nearMesh, lo, hi, vertices, {}, t), "behind ray");
    check(!PickCloser(ray, nearMesh, lo, hi, vertices, std::span(indices).first(5), t), "invalid and incomplete indices");
    check(!PickCloser(ray, glm::mat4(0), lo, hi, vertices, {}, t) && t == 100, "singular and misses preserve distance");
    check(PickCloser({{0,0,2},{0.6,0,-0.8}}, nearMesh, lo, hi, vertices, {}, t) && std::abs(t-5) < 1e-9,
        "oblique ray retains world distance");
    check(!IntersectsBounds(ray, lo, hi, 100), "parallel outside slab");
    check(IntersectsBounds({{1,0,1},ray.direction}, lo, hi, 1), "flat box boundary");
    check(IntersectsBounds({{0,0,0},ray.direction}, {-1,-1,-1}, {1,1,1}, 1), "inside box");
    const glm::vec3 layers[] = {{-1,-1,-5},{1,-1,-5},{0,1,-5},{-1,-1,-1},{1,-1,-1},{0,1,-1}};
    check(PickCloser({{0,0,0},ray.direction}, glm::mat4(1), {-1,-1,-5}, {1,1,-1}, layers, {}, t) && t == 1,
        "nearest triangle within mesh");
    if (!failures) std::cout << "Editor mesh picking tests passed.\n";
    return failures ? 1 : 0;
}
