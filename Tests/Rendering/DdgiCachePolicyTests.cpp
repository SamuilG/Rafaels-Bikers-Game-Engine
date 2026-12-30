// Standalone CPU tests. Build with C++20 and ThirdParty/glm/include.
#include "../../Source/Runtime/Renderer/RenderUtilities/DdgiCachePolicy.hpp"
#include <iostream>
#include <stdexcept>

namespace {
using namespace engine;
using namespace engine::ddgi;

void Check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

void CheckDensity() {
    CacheDensity d;
    constexpr glm::uvec3 dims(16, 8, 12);
    for (int i = 0; i < 600; ++i) {
        d.Add({{}, glm::vec3(.01f)});
        d.Add({{}, {300.f, .1f, 300.f}});
    }
    Check(d.Scale(dims) == .5f, "Tiny props or terrain shrank the near grid");
    for (int i = 0; i < 192; ++i) d.Add({{}, {.05f, 1.f, 5.f}});
    Check(d.Scale(dims) == .4375f, "Wall density ignored");
    for (int i = 0; i < 384; ++i) d.Add({{}, {4.f, .1f, 4.f}});
    Check(d.Scale(dims) == .375f, "Dense stacked floors ignored");
}

void CheckSelection() {
    const auto packet = [](float change, float luma) {
        return std::bit_cast<float>(glm::packHalf2x16({change, luma}));
    };
    Check(CachePriority::Decode(-1.f) == glm::vec2(-1.f, 0.f), "Inactive sentinel decoded as light");
    Check(CachePriority::Decode(packet(.5f, 0.f)) == glm::vec2(.5f, 0.f), "Lost dark probe drift");
    CachePriority policy;
    policy.Reset(60);
    LayerMapping layer{{0, 0, .25f}, {1, 1, 1}, {5, 4, 3}, {}, {1, 0}, true};
    auto pick = [&](float strength = .65f) {
        return policy.Select(layer, BuildFrustum(glm::mat4(1)), {}, 7, 6, strength);
    };
    policy.Observe(3, {1.f, 30.f});
    Check(pick().empty(), "Bright cell behind the frustum won priority");
    policy.Observe(0, {.1f, 0.f});
    Check(pick().empty(), "Black cell consumed priority");
    policy.Observe(0, CachePriority::Decode(packet(.125f, .5f)));
    policy.Observe(1, {.01f, .5f});
    Check(pick().size() == 1 && pick().front() == 0, "Ignored radiance change");
    Check(pick(0.f).empty(), "Zero cache strength consumed priority");
    layer.ring.x = 1;
    Check(pick().size() == 1 && pick().front() == 1, "Wrong wrapped physical slot");
    std::vector<std::uint8_t> samples(60, 1);
    samples[1] = 0;
    policy.Scroll(samples);
    Check(pick().empty(), "Recycled slot kept old light");
    policy.Reset(60);
    layer.ring.x = 0;
    Check(pick().empty(), "Old light survived reset");
}

void CheckBudget() {
    using Q = LocalQueue;
    constexpr std::uint32_t n = 64;
    const LayerMapping layer{{}, {1, 1, 1}, {4, 4, 4}, {}, {1, 0}, true};
    const RenderBounds box{{}, glm::vec3(0)};
    Q queue;
    queue.Reset(n);
    std::vector<std::uint8_t> samples(n, 1);
    std::array<std::uint32_t, n> visits{};
    std::uint32_t cursor = 0, valid = n, remaining = 1000;
    const std::array<std::uint32_t, 8> preferred{0, 0, 1, 1, 2, 3, 4, 5};
    auto tick = [&](std::uint32_t budget) {
        std::array<bool, n> seen{};
        DdgiStatus status;
        std::uint32_t writes = 0, mask = 0;
        const auto walked = queue.Schedule(samples, valid, cursor, budget, .25f, n,
            [](auto i) { return i; }, [&](auto i, auto task) {
                const auto id = (task & 0xffffu) - n;
                Check(i == writes++ && id < n && !seen[id], "Duplicate slot or invalid work order");
                seen[id] = true;
                ++visits[id];
                if (id == 0) mask = task;
            }, status, true, preferred);
        Check(walked && status.prioritized < budget && writes == budget, "Cyclic progress or budget lost");
        return mask;
    };
    samples[0] = 0;
    --valid;
    Check(!(tick(12) & Q::kPriority) && valid == n, "Cold slab preempted by preferred work");
    Check(queue.Mark(layer, box, 0.f, remaining, false, false, true), "Cannot mark light");
    auto mask = tick(12);
    Check((mask & Q::kLight) && !(mask & (Q::kCheck | Q::kRigid)), "Light moved a probe");
    tick(12);
    Check(queue.Mark(layer, box, 0.f, remaining, true, true) &&
        queue.Mark(layer, box, 0.f, remaining, false, false, true) &&
        queue.Mark(layer, box, 0.f, remaining), "Cannot mark overlapping changes");
    mask = tick(12);
    const auto all = Q::kLight | Q::kSkin | Q::kSkinSurface | Q::kRigid | Q::kCheck | Q::kPriority;
    Check((mask & all) == all, "Combined light/rigid/skin task lost a tag");
    visits.fill(0);
    for (int i = 0; i < 32; ++i) tick(12);
    Check(*std::min_element(visits.begin(), visits.end()) > 0, "Visible cells starved ordinary work");
    for (std::uint32_t budget = 1; budget <= n; ++budget) tick(budget);
}
} // namespace

int main() {
    try {
        CheckDensity();
        CheckSelection();
        CheckBudget();
        std::cout << "PASS cache density, packed feedback, frustum, scrolling, light tags and unique work\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
