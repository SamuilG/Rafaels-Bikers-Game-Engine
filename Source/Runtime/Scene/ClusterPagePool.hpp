#pragma once

#include "ClusterPageSource.hpp"
#include "../UserState/RenderSettings.hpp"
#include <algorithm>
#include <cstring>
#include <span>

namespace engine {

// One index range never straddles two physical pages. A zero page ID
// identifies pinned data, a zero entry in the GPU table means absent.
struct ClusterPagePack {
    static constexpr uint32_t Words = ClusterPageSource::PageBytes / sizeof(uint32_t);
    struct Range { uint32_t page, first; };
    std::vector<uint32_t> data;

    Range Append(std::span<const uint32_t> indices) {
        if (indices.empty() || indices.size() > Words) return {};
        if (data.size() % Words + indices.size() > Words) Pad();
        const auto start = uint32_t(data.size());
        data.insert(data.end(), indices.begin(), indices.end());
        return {start / Words + 1, start % Words};
    }
    void Pad() { data.resize((data.size() + Words - 1) / Words * Words); }
};

// Only the render thread changes this mapping. A table snapshot belongs
// to one fence slot. Slot reuse on the GPU is ordered by queue barriers.
class ClusterPagePool {
public:
    static constexpr uint32_t UploadLimit = 16;
    static constexpr uint32_t PageBytes = ClusterPageSource::PageBytes;
    struct Upload { uint32_t firstIndex; };

    ClusterPagePool(uint32_t pages, uint32_t capacity, uint32_t first)
        : mFirst(first), mTable(pages), mPages(pages), mOwners(capacity, Empty) {
        mDemand.reserve(pages);
        mStats.virtualPages = pages;
        mStats.capacityPages = capacity;
    }
    const ClusterStreamStatistics& Stats() const { return mStats; }
    std::span<const uint32_t> Table() const { return mTable; }
    uint32_t MaxUploads() const { return std::min(UploadLimit, mStats.capacityPages); }

    // Input is the last completed frame's visible preferred triangle count
    // per page, independent of the representation drawn on a miss.
    template<class Source>
    uint32_t Update(Source& source, std::span<const uint32_t> scores, void* staging, Upload* copies) {
        ++mFrame;
        mStats.uploads = mStats.uploadBytes = mStats.evictions = 0;
        mStats.requestedPages = mStats.missingPages = 0;
        mDemand.clear();
        for (uint32_t i = 0; i < std::min(scores.size(), mTable.size()); ++i) {
            auto& info = mPages[i];
            if (!scores[i]) {
                // Guard recently visible residents across a short jitter cycle.
                // Refresh the age only on real visibility, never on a hold.
                if (mTable[i] && mFrame - info.last <= 4) mDemand.push_back(i);
                continue;
            }
            info.weight = scores[i];
            ++mStats.requestedPages;
            if (!mTable[i]) ++mStats.missingPages;
            if (!mPages[i].failed) mDemand.push_back(i);
        }
        // Stable admission prevents a fixed oversubscribed view from
        // continuously ejecting the pages it will need on the next frame.
        if (mStats.missingPages) {
            const auto priority = [&](uint32_t i) { return uint64_t(mPages[i].weight) * (mTable[i] ? 5 : 4); };
            std::sort(mDemand.begin(), mDemand.end(), [&](uint32_t a, uint32_t b) {
                const auto x = priority(a), y = priority(b);
                if (x != y) return x > y;
                const auto ageA = mFrame - mPages[a].last, ageB = mFrame - mPages[b].last;
                return ageA != ageB ? ageA < ageB : a < b;
            });
            if (mDemand.size() > mOwners.size()) mDemand.resize(mOwners.size());
        }
        for (uint32_t page : mDemand) {
            auto& info = mPages[page];
            info.keep = mFrame;
            if (!scores[page]) continue;
            info.recurring = info.last != 0 && mFrame - info.last <= 16;
            info.last = mFrame;
        }
        auto spare = mOwners.size() - mDemand.size();
        uint32_t page;
        while (mStats.uploads < MaxUploads() && source.TryPop(page, mPayload)) {
            auto& info = mPages[page];
            info.pending = false;
            if (mPayload.size() != ClusterPagePack::Words) {
                info.failed = true;
                ++mStats.failedPages;
                continue;
            }
            if (mTable[page]) continue;
            if (info.last != mFrame) {
                // A silhouette can alternate in and out of Hi-Z on consecutive
                // jitter samples. Admit recurring reads into spare slots only.
                // An abandoned camera view must not displace current demand.
                if (!spare || !mStats.requestedPages || !info.recurring || mFrame - info.last > 2) continue;
                --spare;
                info.keep = mFrame;
            }
            auto victim = mOwners.end();
            for (auto it = mOwners.begin(); it != mOwners.end(); ++it) {
                if (*it == Empty) { victim = it; break; }
                if (mPages[*it].keep == mFrame) continue;
                if (victim == mOwners.end() || mPages[*it].last < mPages[*victim].last) victim = it;
            }
            if (victim == mOwners.end()) continue;
            if (*victim != Empty) {
                mTable[*victim] = 0;
                ++mStats.evictions;
            } else ++mStats.residentPages;
            *victim = page;
            const auto first = mFirst + uint32_t(victim - mOwners.begin()) * ClusterPagePack::Words;
            std::memcpy(static_cast<unsigned char*>(staging) + mStats.uploadBytes, mPayload.data(), PageBytes);
            mStats.uploadBytes += PageBytes;
            copies[mStats.uploads++] = {first};
            mTable[page] = first + 1;
        }
        for (uint32_t id : mDemand) {
            if (mTable[id] || mPages[id].pending || mPages[id].failed) continue;
            if (!source.Request(id)) break;
            mPages[id].pending = true;
        }
        return mStats.uploads;
    }

private:
    static constexpr uint32_t Empty = UINT32_MAX;
    struct Page {
        uint64_t last = 0, keep = 0;
        uint32_t weight = 0;
        bool pending = false, failed = false, recurring = false;
    };
    uint64_t mFrame = 0;
    uint32_t mFirst;
    std::vector<uint32_t> mTable;
    std::vector<Page> mPages;
    std::vector<uint32_t> mOwners, mDemand, mPayload;
    ClusterStreamStatistics mStats;
};

} // namespace engine
