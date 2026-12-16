#include "ClusterPageSource.hpp"
#include <ThirdParty/zstd/src/common/xxhash.h>
#include <array>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>

namespace engine {
namespace {
namespace fs = std::filesystem;
constexpr auto PageBytes = ClusterPageSource::PageBytes;
constexpr auto PageWords = PageBytes / sizeof(uint32_t);
constexpr uint64_t Version = 1;
using Header = std::array<uint64_t, 5>; // signature, version, page size, count, content key

// Only the small fixed header is read on a hit. Never allocate from a disk
// count or trust a checksum supplied by the cache itself.
std::ifstream OpenPages(const std::vector<uint32_t>& words, const std::vector<uint64_t>& hashes,
    fs::path& repair) {
    const auto key = XXH64(hashes.data(), hashes.size() * sizeof(uint64_t), Version);
    const Header expected{0x5345474150435453ull, Version, PageBytes, hashes.size(), key};
    const auto bytes = std::streamsize(words.size() * sizeof(uint32_t));
    const auto path = fs::path("Intermediate/ClusterLodCache") / (std::to_string(key) + ".cpages");
    const auto open = [&]() -> std::ifstream {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file || file.tellg() != bytes + std::streamoff(sizeof(Header))) return {};
        Header actual;
        file.seekg(0);
        if (!file.read(reinterpret_cast<char*>(actual.data()), sizeof(actual)) || actual != expected) return {};
        return file;
    };
    repair = path;
    repair += ".repair";
    if (!fs::exists(repair)) {
        if (auto cached = open(); cached.is_open()) return cached;
    }
    fs::create_directories(path.parent_path());
    auto temp = path;
    temp += "." + std::to_string(std::random_device{}()) + ".tmp";
    std::ofstream output(temp, std::ios::binary | std::ios::noreplace);
    if (!output) return {};
    try {
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output.write(reinterpret_cast<const char*>(expected.data()), sizeof(expected));
        output.write(reinterpret_cast<const char*>(words.data()), bytes);
        output.close();
        fs::rename(temp, path);
        std::error_code ignored;
        fs::remove(repair, ignored);
    } catch (const std::exception&) {
        output.exceptions(std::ios::goodbit);
        if (output.is_open()) output.close();
        std::error_code ignored;
        fs::remove(temp, ignored);
    }
    return open(); // Another process may have published the same content.
}
} // namespace

struct ClusterPageSource::State {
    const uint32_t count;
    std::vector<uint32_t> memory;
    std::vector<uint64_t> hashes;
    std::ifstream file;
    fs::path repair;

    // Each slot stays reserved from Request to TryPop, including during I/O.
    // Only the render thread advances consumed and checks for duplicates.
    struct Slot {
        uint32_t page = 0;
        std::vector<uint32_t> words;
    };
    std::array<Slot, 64> slots;
    uint64_t consumed = 0;
    std::atomic<uint64_t> requested{0}, completed{0};
    std::jthread worker; // Destroyed first, before any data it reads.

    explicit State(std::vector<uint32_t>&& words)
        : count(uint32_t(words.size() / PageWords)), memory(std::move(words)) {
        try {
            hashes.resize(count);
            for (size_t i = 0; i < count; ++i)
                hashes[i] = XXH64(memory.data() + i * PageWords, PageBytes, 0);
            file = OpenPages(memory, hashes, repair);
        } catch (const std::exception&) {
            // An unavailable or read-only cache never prevents rendering.
        }
        try {
            worker = std::jthread([this] { Run(); });
            if (file.is_open()) std::vector<uint32_t>().swap(memory);
        } catch (const std::exception&) {
            // If the OS cannot start a thread, serve bounded memory copies.
            // No Request or TryPop ever touches the file.
        }
    }

    ~State() {
        requested.store(UINT64_MAX, std::memory_order_release);
        requested.notify_one();
    }

    void Read(Slot& slot) noexcept try {
        auto& out = slot.words;
        out.resize(PageWords);
        const auto page = size_t(slot.page);
        if (!memory.empty()) {
            std::memcpy(out.data(), memory.data() + page * PageWords, PageBytes);
        } else {
            file.clear(); // An earlier failed read must not poison other pages.
            file.seekg(std::streamoff(sizeof(Header) + page * PageBytes));
            if (!file.read(reinterpret_cast<char*>(out.data()), PageBytes)) {
                out.clear();
                return;
            }
        }
        // Even if the hash table allocation failed, the original in-memory
        // page is still available for a direct checksum comparison.
        const auto expected = hashes.empty() ? XXH64(memory.data() + page * PageWords, PageBytes, 0) : hashes[page];
        if (XXH64(out.data(), PageBytes, 0) != expected) {
            out.clear();
            // Keep other pages readable now. Rebuild from the verified
            // geometry on the next open even if size and header were intact.
            if (file.is_open()) std::ofstream(repair, std::ios::binary | std::ios::noreplace).put('1');
        }
    } catch (const std::exception&) {
        slot.words.clear();
    }

    void Run() {
        uint64_t next = 0;
        for (;;) {
            const auto end = requested.load(std::memory_order_acquire);
            if (end == UINT64_MAX) return;
            if (end == next) {
                requested.wait(end, std::memory_order_relaxed);
                continue;
            }
            Read(slots[next % slots.size()]);
            completed.store(++next, std::memory_order_release);
        }
    }
};

ClusterPageSource::ClusterPageSource(std::vector<uint32_t>&& words) {
    if (!words.empty() && words.size() % PageWords == 0 && words.size() / PageWords <= UINT32_MAX)
        state = std::make_unique<State>(std::move(words));
}

ClusterPageSource::~ClusterPageSource() = default;
ClusterPageSource::ClusterPageSource(ClusterPageSource&&) noexcept = default;
ClusterPageSource& ClusterPageSource::operator=(ClusterPageSource&&) noexcept = default;

bool ClusterPageSource::OnDisk() const {
    return state && state->memory.empty();
}

bool ClusterPageSource::Request(uint32_t page) {
    if (!state || page >= state->count) return false;
    auto& s = *state;
    const auto end = s.requested.load(std::memory_order_relaxed);
    if (end - s.consumed >= s.slots.size()) return false;
    for (auto i = s.consumed; i < end; ++i)
        if (s.slots[i % s.slots.size()].page == page) return false;
    auto& slot = s.slots[end % s.slots.size()];
    slot.page = page;
    s.requested.store(end + 1, std::memory_order_release);
    if (s.worker.joinable()) s.requested.notify_one();
    else {
        s.Read(slot);
        s.completed.store(end + 1, std::memory_order_release);
    }
    return true;
}

bool ClusterPageSource::TryPop(uint32_t& page, std::vector<uint32_t>& words) {
    if (!state || state->consumed == state->completed.load(std::memory_order_acquire)) return false;
    auto& slot = state->slots[state->consumed++ % state->slots.size()];
    page = slot.page;
    words.swap(slot.words);
    return true;
}

} // namespace engine
