/**
 * @file SnapshotBuffer.cpp
 * @brief Seqlock double buffer for tracked-object snapshots.
 */
#include "PMTrack/Pipeline/SnapshotBuffer.h"

#include <algorithm>
#include <cstring>

namespace pmt {

void SnapshotBuffer::Publish(int64_t seq, int64_t deviceTimestampUs, const pmt_object_t* objs,
                             int32_t count) noexcept {
    Buf& b = bufs_[static_cast<size_t>(back_)];
    const int32_t n = std::max<int32_t>(0, std::min<int32_t>(count, kMaxObjects));

    const uint32_t v = b.version.load(std::memory_order_relaxed);
    // Release: everything published into the other buffer is visible to a reader that sees this odd value.
    b.version.store(v + 1, std::memory_order_release); // odd: write in progress
    std::atomic_thread_fence(std::memory_order_release);
    b.seq.store(seq, std::memory_order_relaxed);
    b.deviceTs.store(deviceTimestampUs, std::memory_order_relaxed);
    b.count.store(n, std::memory_order_relaxed);
    for (int32_t i = 0; i < n; ++i) {
        uint64_t w[kWordsPerObject];
        std::memcpy(w, &objs[i], sizeof(pmt_object_t));
        for (size_t k = 0; k < kWordsPerObject; ++k) {
            b.words[static_cast<size_t>(i) * kWordsPerObject + k].store(w[k], std::memory_order_relaxed);
        }
    }
    b.version.store(v + 2, std::memory_order_release); // even: stable
    back_ = 1 - back_;
}

bool SnapshotBuffer::Read(pmt_object_t* out, int32_t capacity, int32_t* count, int64_t* seq,
                          int64_t* deviceTimestampUs) const noexcept {
    for (;;) {
        // Choose the completed buffer with the highest sequence.
        int best = -1;
        int64_t bestSeq = -1;
        uint32_t bestVersion = 0;
        for (int i = 0; i < 2; ++i) {
            const Buf& b = bufs_[static_cast<size_t>(i)];
            const uint32_t v = b.version.load(std::memory_order_acquire);
            if (v & 1u) continue; // being written: the other buffer holds the newest complete snapshot
            const int64_t s = b.seq.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (b.version.load(std::memory_order_relaxed) != v) continue;
            if (s > bestSeq) {
                best = i;
                bestSeq = s;
                bestVersion = v;
            }
        }
        if (best < 0) continue;

        const Buf& b = bufs_[static_cast<size_t>(best)];
        const int64_t ts = b.deviceTs.load(std::memory_order_relaxed);
        const int32_t n = std::min(b.count.load(std::memory_order_relaxed), std::max<int32_t>(capacity, 0));
        for (int32_t i = 0; i < n; ++i) {
            uint64_t w[kWordsPerObject];
            for (size_t k = 0; k < kWordsPerObject; ++k) {
                w[k] = b.words[static_cast<size_t>(i) * kWordsPerObject + k].load(std::memory_order_relaxed);
            }
            std::memcpy(&out[i], w, sizeof(pmt_object_t));
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        if (b.version.load(std::memory_order_relaxed) != bestVersion) continue; // overwritten while copying
        *count = n;
        *seq = bestSeq;
        *deviceTimestampUs = ts;
        return bestSeq != 0;
    }
}

int64_t SnapshotBuffer::LatestSeq() const noexcept {
    for (;;) {
        int64_t best = -1;
        for (int i = 0; i < 2; ++i) {
            const Buf& b = bufs_[static_cast<size_t>(i)];
            const uint32_t v = b.version.load(std::memory_order_acquire);
            if (v & 1u) continue;
            const int64_t s = b.seq.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (b.version.load(std::memory_order_relaxed) == v) best = std::max(best, s);
        }
        if (best >= 0) return best;
    }
}

} // namespace pmt
