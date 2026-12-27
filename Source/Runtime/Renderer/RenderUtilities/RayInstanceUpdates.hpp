#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace engine {

// A TLAS for an animated scene lives in one flight slot. When the fence
// signals, include every change since this slot was last used, even if
// the immediately preceding submission only moved a different object.
class RayInstanceUpdates {
    static constexpr std::uint32_t kPage = 64; // 4 KiB of Vulkan instances
    std::vector<std::uint64_t> versions;
    std::uint64_t latest{};
    std::uint32_t count{};

public:
    struct Ranges {
        struct Span { std::uint32_t first, count; };
        std::array<Span, 8> writes{};
        std::uint32_t size{};
    };

    void Reset(std::uint32_t instances) {
        count = instances;
        latest = 0;
        versions.assign((instances + kPage - 1) / kPage, 0);
    }

    void Mark(std::uint32_t instance, std::uint64_t sequence) {
        versions[instance / kPage] = latest = sequence;
    }

    Ranges Since(std::uint64_t sequence) const {
        Ranges out;
        if (sequence >= latest) return out;
        for (std::uint32_t i = 0; i < versions.size();) {
            if (versions[i] <= sequence) { ++i; continue; }
            // Bound the number of mappings on highly scattered motion.
            if (out.size == out.writes.size()) {
                out.writes[0] = {0, count};
                out.size = 1;
                break;
            }
            const auto first = i * kPage;
            do { ++i; } while (i < versions.size() && versions[i] > sequence);
            out.writes[out.size++] = {first, std::min(count, i * kPage) - first};
        }
        return out;
    }
};

} // namespace engine
