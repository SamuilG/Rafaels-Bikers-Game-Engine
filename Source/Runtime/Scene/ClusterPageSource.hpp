#pragma once

#include <cstdint>
#include <memory>
#include <vector>

namespace engine {

// One render-thread producer/consumer and one CPU-only reader. The source
// takes ownership of a contiguous, whole-page array of packed index words.
class ClusterPageSource {
public:
    static constexpr uint32_t PageBytes = 64 * 1024;

    explicit ClusterPageSource(std::vector<uint32_t>&& words);
    ~ClusterPageSource();
    ClusterPageSource(ClusterPageSource&&) noexcept;
    ClusterPageSource& operator=(ClusterPageSource&&) noexcept;

    bool OnDisk() const;
    // Reject out-of-range and duplicate requests, or a full 64-page queue.
    bool Request(uint32_t zeroBasedPage);
    // False means no result yet. A completed read with empty words failed.
    bool TryPop(uint32_t& zeroBasedPage, std::vector<uint32_t>& words);

private:
    struct State;
    std::unique_ptr<State> state;
};

} // namespace engine
