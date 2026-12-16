#include "Runtime/Scene/ClusterPagePool.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <random>
#include <stdexcept>
#include <thread>

using engine::ClusterPageSource;
using engine::ClusterPagePack;
using engine::ClusterPagePool;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using Words = std::vector<uint32_t>;
constexpr size_t PageBytes = ClusterPageSource::PageBytes;
static_assert(PageBytes % sizeof(uint32_t) == 0);
constexpr size_t PageWords = PageBytes / sizeof(uint32_t);
const fs::path Directory = "Intermediate/ClusterLodCache";

static void Require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

static Words Packed(size_t pages) {
    Words words(pages * PageWords);
    for (size_t i = 0; i + 17 < words.size(); ++i)
        words[i] = (uint32_t(i) * 0x9e3779b9u) ^ uint32_t(i / PageWords);
    return words;
}

static void Expect(ClusterPageSource& source, uint32_t page, const Words& expected, Words& output) {
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    uint32_t result = UINT32_MAX;
    while (!source.TryPop(result, output)) {
        Require(std::chrono::steady_clock::now() < deadline, "Timed out waiting for a page");
        std::this_thread::sleep_for(1ms);
    }
    Require(result == page, "Wrong completed page ID");
    if (expected.empty()) Require(output.empty(), "Corrupt or incomplete page was returned");
    else Require(output.size() == PageWords && std::equal(output.begin(), output.end(),
        expected.begin() + page * PageWords), "Page contents or padding changed");
}

static void TestQueue() {
    const auto words = Packed(65);
    ClusterPageSource first{Words(words)};
    Require(first.OnDisk(), "Disk cache creation failed");
    Words output{123};
    uint32_t page = UINT32_MAX;
    Require(!first.TryPop(page, output) && output == Words{123} && page == UINT32_MAX, "Unexpected completion");
    Require(!first.Request(65) && !first.Request(UINT32_MAX), "Out-of-bounds request accepted");
    for (uint32_t i = 0; i < 64; ++i)
        Require(first.Request(i) && !first.Request(i), "Duplicate or rejected page");
    std::this_thread::sleep_for(20ms);
    Require(!first.Request(64), "Completed but unconsumed pages lost their slots");
    ClusterPageSource source(std::move(first));
    Require(!first.OnDisk() && !first.Request(1), "Moved-from source accepted work");
    for (uint32_t i = 0; i < 512; ++i) {
        Expect(source, i % 65, words, output);
        Require(!source.Request((i + 1) % 65), "In-flight duplicate accepted");
        Require(source.Request((i + 64) % 65) && !source.Request(i % 65), "Capacity accounting drifted");
    }
    for (uint32_t i = 512; i < 576; ++i) Expect(source, i % 65, words, output);
    Require(!source.TryPop(page, output), "Completion delivered twice");
    Require(source.Request(0), "Consumed ID could not be reused");
    Expect(source, 0, words, output);
    std::puts("PASS async reads, queue limit, duplicate suppression, move, ring reuse and padding");
}

static void TestStorage(const fs::path& path) {
    const auto words = Packed(65);
    const auto bytes = fs::file_size(path);
    const auto header = bytes - words.size() * sizeof(uint32_t);
    Require(header == sizeof(uint64_t) * 5, "Unexpected page store header");
    fs::last_write_time(path, fs::last_write_time(path) - 24h);
    const auto stamp = fs::last_write_time(path);
    Words output;
    {
        ClusterPageSource source{Words(words)};
        Require(source.OnDisk() && fs::last_write_time(path) == stamp, "Warm hit rewrote the cache");
        Require(source.Request(64), "Last page request failed");
        Expect(source, 64, words, output);
    }
    {
        // A valid header and exact length must never authenticate the payload.
        std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
        file.seekp(std::streamoff(header + PageBytes * 3));
        file.put(char(0x7f));
        Require(bool(file), "Could not corrupt test payload");
    }
    {
        ClusterPageSource source{Words(words)};
        Require(source.OnDisk() && source.Request(3) && source.Request(2), "Cache reader unavailable");
        Expect(source, 3, {}, output);
        Expect(source, 2, words, output);
    }
    {
        ClusterPageSource source{Words(words)};
        Require(source.OnDisk() && source.Request(3), "Same-size corruption was not repaired");
        Expect(source, 3, words, output);
        fs::resize_file(path, bytes - 1);
        Require(source.Request(64) && source.Request(1), "Short read test setup failed");
        Expect(source, 64, {}, output);
        Expect(source, 1, words, output);
    }
    {
        ClusterPageSource source{Words(words)};
        Require(source.OnDisk() && fs::file_size(path) == bytes && source.Request(3), "Truncation not repaired");
        Expect(source, 3, words, output);
    }
    {
        const uint64_t huge = UINT64_MAX;
        std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
        file.seekp(3 * sizeof(uint64_t));
        file.write(reinterpret_cast<const char*>(&huge), sizeof(huge));
        Require(bool(file), "Could not corrupt test header");
    }
    {
        ClusterPageSource source{Words(words)};
        Require(source.OnDisk() && source.Request(0) && !source.Request(65), "Untrusted page count was used");
        Expect(source, 0, words, output);
        std::ifstream file(path, std::ios::binary);
        uint64_t count = 0;
        file.seekg(3 * sizeof(uint64_t));
        file.read(reinterpret_cast<char*>(&count), sizeof(count));
        Require(count == 65, "Bad header was not repaired");
        auto changed = words;
        changed.back() = 42;
        ClusterPageSource other{Words(changed)};
        Require(other.OnDisk() && other.Request(64), "Changed content failed to open");
        Expect(other, 64, changed, output);
        Require(source.Request(64), "Original content was displaced");
        Expect(source, 64, words, output);
    }
    std::puts("PASS content key, warm hit, disk integrity, short reads, header validation and repair");
}

static void TestMemory() {
    // A regular file in place of the cache directory forces portable I/O
    // failure even if the test runner can bypass read-only permissions.
    std::ofstream(Directory).put('x');
    const auto words = Packed(3);
    ClusterPageSource source{Words(words)};
    Require(!source.OnDisk() && source.Request(2) && !source.Request(2), "Memory fallback unavailable");
    Words output;
    Expect(source, 2, words, output);
    for (unsigned i = 0; i < 32; ++i) {
        Require(source.Request(1) && source.Request(0), "Scene switch setup failed");
        source = ClusterPageSource{Words(words)};
    }
    Require(source.Request(2), "Replacement source unavailable");
    Expect(source, 2, words, output);
    ClusterPageSource empty{Words{}}, partial{Words(PageWords + 1)};
    Require(!empty.OnDisk() && !empty.Request(0) && !partial.OnDisk() && !partial.Request(0),
        "Empty or malformed input accepted");
    std::puts("PASS unavailable cache, memory reads, scene replacement and malformed input");
}

static void TestPacking() {
    ClusterPagePack pack;
    Require(!pack.Append({}).page && !pack.Append(Words(PageWords + 1)).page && pack.data.empty(),
        "Invalid ranges consumed virtual address space");
    auto append = [&](size_t size, uint32_t tag, uint32_t page, size_t first) {
        const Words indices(size, tag);
        const auto r = pack.Append(indices);
        Require(r.page == page && r.first == first && first + size <= PageWords,
            "Group crossed a page or lost its local offset");
        const auto start = (page - 1) * PageWords + first;
        Require(pack.data.size() == start + size &&
            std::equal(indices.begin(), indices.end(), pack.data.begin() + start), "Packed data changed");
    };
    append(PageWords - 6, 1, 1, 0);
    append(3, 2, 1, PageWords - 6);
    append(6, 3, 2, 0); // Too large for the three remaining words.
    append(PageWords, 4, 3, 0);
    pack.Pad();
    Require(pack.data.size() == 3 * PageWords && !pack.data[PageWords - 1] && !pack.data[2 * PageWords - 1],
        "Internal page padding or exact fit failed");
    append(3, 5, 4, 0);
    pack.Pad();
    Require(pack.data.size() == 4 * PageWords && !pack.data.back(), "Last page not zero padded");
    std::puts("PASS page packing, page-local offsets and zero padding");
}

struct FakeSource {
    Words requests;
    std::deque<uint32_t> ready;
    uint32_t failed = UINT32_MAX;
    bool full = false;
    bool Request(uint32_t page) {
        if (full) return false;
        requests.push_back(page);
        return true;
    }
    bool TryPop(uint32_t& page, Words& words) {
        if (ready.empty()) return false;
        page = ready.front();
        ready.pop_front();
        if (failed == page) words.clear();
        else words.assign(PageWords, page + 1);
        return true;
    }
};

struct PoolTest {
    ClusterPagePool pool;
    FakeSource source;
    Words staging;
    std::array<ClusterPagePool::Upload, 16> copies{};
    PoolTest(uint32_t pages, uint32_t capacity, uint32_t first)
        : pool(pages, capacity, first), staging(pool.MaxUploads() * PageWords + 1, UINT32_MAX) {
        Require(pool.MaxUploads() == std::min(16u, capacity) && pool.Stats().virtualPages == pages &&
            pool.Stats().capacityPages == capacity, "Incorrect pool limits");
    }
    void Tick(const Words& scores, uint32_t uploads = 0) {
        const auto n = pool.Update(source, scores, staging.data(), copies.data());
        Require(n == uploads && pool.Stats().uploads == n && pool.Stats().uploadBytes == n * PageBytes &&
            staging.back() == UINT32_MAX, "Incorrect upload count, byte count or staging overrun");
        Require(pool.Stats().residentPages == std::count_if(pool.Table().begin(), pool.Table().end(),
            [](uint32_t p) { return p != 0; }), "Resident page accounting drifted");
    }
    void CheckUpload(size_t i, uint32_t page, uint32_t first) const {
        Require(copies[i].firstIndex == first && pool.Table()[page] == first + 1,
            "Physical index offset or one-based GPU mapping changed");
        const auto start = staging.begin() + i * PageWords;
        Require(std::all_of(start, start + PageWords, [page](uint32_t x) { return x == page + 1; }),
            "Wrong staging bytes for a physical page");
    }
};

static void TestResidency() {
    PoolTest t(4, 2, 37);
    auto& s = t.source;
    const auto& stats = t.pool.Stats();
    t.Tick({});
    Require(s.requests.empty() && !stats.requestedPages, "Empty feedback requested pages");
    t.Tick({0, 0, 0, 0, UINT32_MAX});
    Require(s.requests.empty() && !stats.requestedPages, "Trailing feedback accessed a nonexistent page");
    t.Tick({0, 10, 0, 0});
    t.Tick({0, 10, 0, 0});
    Require(s.requests == Words{1} && stats.missingPages == 1, "Repeated request while pending");
    s.ready = {1};
    t.Tick({});
    Require(!stats.residentPages && s.ready.empty(), "Stale completion uploaded without demand");
    t.Tick({5, 10, 0, 0});
    Require(s.requests == Words{1, 1, 0}, "Dropped page could not be requested again");
    s.ready = {1, 0};
    t.Tick({5, 10, 0, 0}, 2);
    t.CheckUpload(0, 1, 37);
    t.CheckUpload(1, 0, 37 + PageWords);
    t.Tick({0, 5, 0, 0}); // Page 0 is now older than page 1.
    t.Tick({0, 0, 7, 0});
    s.ready = {2};
    t.Tick({0, 0, 7, 0}, 1);
    t.CheckUpload(0, 2, 37 + PageWords);
    Require(stats.evictions == 1 && !t.pool.Table()[0] && t.pool.Table()[1] == 38,
        "Least recently used page was not unmapped");
    t.Tick({0, 0, 0, 9});
    s.ready = {3};
    t.Tick({0, 5, 7, 0});
    Require(!stats.evictions && !stats.missingPages && !t.pool.Table()[3], "Obsolete completion displaced a hit");
    PoolTest jitter(3, 2, 11);
    jitter.Tick({1, 1, 0});
    jitter.source.ready = {0, 1};
    jitter.Tick({1, 0, 0}, 1);
    jitter.Tick({1, 1, 0});
    jitter.source.ready = {1};
    jitter.Tick({1, 0, 0}, 1);
    jitter.Tick({1, 1, 0});
    Require(!jitter.pool.Stats().missingPages && jitter.source.requests.size() == 3,
        "Alternating demand never settled despite spare capacity");
    std::puts("PASS jittered demand, stale results, physical index offsets and eviction");
}

static void TestOverload() {
    PoolTest t(5, 2, 0);
    const Words equal(5, 100);
    t.Tick(equal);
    Require(t.source.requests == Words{0, 1}, "Tied demand was not stably ordered");
    t.source.ready = {0, 1};
    t.Tick(equal, 2);
    t.CheckUpload(0, 0, 0);
    t.CheckUpload(1, 1, PageWords);
    for (unsigned i = 0; i < 32; ++i) t.Tick({100, 100, 124, 124, 124});
    Require(t.source.requests.size() == 2 && t.pool.Stats().missingPages == 3 &&
        t.pool.Stats().requestedPages == 5, "Small score differences caused churn");
    t.Tick({100, 100, 126, 100, 100});
    Require(t.source.requests == Words{0, 1, 2}, "Strong demand did not replace a lower priority page");
    t.source.ready = {2};
    t.Tick({100, 100, 126, 100, 100}, 1);
    t.CheckUpload(0, 2, PageWords);
    for (unsigned i = 0; i < 32; ++i) t.Tick(equal);
    Require(t.source.requests.size() == 3 && !t.pool.Table()[1], "Fixed oversubscribed view kept replacing pages");
    PoolTest cycle(3, 2, 0);
    cycle.Tick({5, 8, 0});
    cycle.source.ready = {1, 0};
    cycle.Tick({5, 8, 0}, 2);
    for (unsigned i = 0; i < 32; ++i)
        cycle.Tick(i % 2 == 0 ? Words{0, 8, 5} : Words{5, 8, 0});
    Require(cycle.source.requests.size() == 2, "Jitter at capacity caused repeated uploads");
    for (int i = 0; i < 6; ++i) cycle.Tick({0, 8, 5});
    Require(cycle.source.requests.size() == 3, "Hold did not expire after a camera change");
    std::puts("PASS stable admission under oversubscription and changed demand");
}

static void TestFailedPages() {
    PoolTest zero(3, 0, 0);
    const Words scores{1, 3, 2};
    zero.Tick(scores);
    Require(zero.source.requests.empty(), "Zero capacity still issued reads");
    PoolTest t(3, 1, 0);
    t.source.full = true;
    t.Tick(scores);
    t.source.full = false;
    t.Tick(scores);
    Require(t.source.requests == Words{1}, "Failed enqueue was not retried");
    t.source.failed = 1;
    t.source.ready = {1};
    t.Tick(scores);
    t.Tick(scores);
    Require(t.source.requests == Words{1, 2} && !t.pool.Table()[1], "Failed page displaced valid work");
    t.source.ready = {2};
    t.Tick(scores, 1);
    t.CheckUpload(0, 2, 0);
    t.Tick(scores);
    Require(t.source.requests.size() == 2 && t.pool.Stats().failedPages == 1 && t.pool.Stats().missingPages == 2,
        "Failed page was requested again or counted as resident");
    std::puts("PASS missing pages, retry after queue saturation and permanent read failure");
}

static void TestUploadLimit() {
    PoolTest t(20, 20, 3);
    const Words scores(20, 1);
    t.Tick(scores);
    for (auto page : t.source.requests) t.source.ready.push_back(page);
    t.Tick(scores, 16);
    for (uint32_t i = 0; i < 16; ++i) t.CheckUpload(i, i, 3 + i * ClusterPagePack::Words);
    Require(t.source.ready.size() == 4 && !t.pool.Table()[16], "Upload burst was not bounded at 16 pages");
    t.Tick(scores, 4);
    for (uint32_t i = 16; i < 20; ++i) t.CheckUpload(i - 16, i, 3 + i * ClusterPagePack::Words);
    t.Tick({});
    Require(t.pool.Stats().residentPages == 20 && t.source.requests.size() == 20, "Unexpected page loss or reread");
    std::puts("PASS 16-page frame upload budget and deferred completions");
}

int main() try {
    TestPacking();
    TestResidency();
    TestOverload();
    TestFailedPages();
    TestUploadLimit();
    const auto cwd = fs::current_path();
    const auto tmp = fs::temp_directory_path() / ("cluster-pages-" + std::to_string(std::random_device{}()));
    Require(fs::create_directory(tmp), "Could not isolate test cache");
    fs::current_path(tmp);
    TestQueue();
    TestStorage(fs::directory_iterator(Directory)->path());
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(Directory)) files.push_back(entry.path());
    Require(files.size() == 2, "Unexpected temporary files or missing content store");
    for (const auto& path : files) fs::remove(path);
    fs::remove(Directory);
    TestMemory();
    fs::remove(Directory);
    fs::remove(Directory.parent_path());
    fs::current_path(cwd);
    fs::remove(tmp);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "FAIL %s\n", e.what());
    return 1;
}
