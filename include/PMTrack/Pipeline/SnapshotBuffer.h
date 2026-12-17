/**
 * @file SnapshotBuffer.h
 * @brief Double-buffered object snapshot, swapped by sequence lock (single writer, many readers).
 *
 * The writer fills the back buffer inside a per-buffer sequence lock (odd version = being written)
 * and then the roles swap. Readers pick the completed buffer with the highest sequence number and
 * copy it, retrying if the writer touched it meanwhile, so a returned snapshot is always internally
 * consistent (never a mix of two frames) and a reader never goes back to an older sequence than it
 * has already seen. All shared storage is std::atomic words, so there is no data race even in the
 * retry window. Publishing and reading never allocate and never block (readers may spin briefly).
 */
#pragma once

#include <array>
#include <atomic>
#include <cstdint>

#include "PMTrack/C_API/Types.h"

namespace pmt {

class SnapshotBuffer {
public:
    /** @brief Maximum objects per snapshot (extra objects are truncated). */
    static constexpr int kMaxObjects = 64;

    /** @brief Writer thread only: publish a new snapshot with sequence @p seq. */
    void Publish(int64_t seq, int64_t deviceTimestampUs, const pmt_object_t* objs,
                 int32_t count) noexcept;

    /**
     * @brief Any thread: copy the latest consistent snapshot.
     * @param capacity Objects that fit in @p out; at most that many are written.
     * @return false only if nothing was ever published (outputs then zero).
     */
    bool Read(pmt_object_t* out, int32_t capacity, int32_t* count, int64_t* seq,
              int64_t* deviceTimestampUs) const noexcept;

    /** @brief Sequence of the latest snapshot, 0 if none. */
    int64_t LatestSeq() const noexcept;

private:
    static constexpr size_t kWordsPerObject = sizeof(pmt_object_t) / 8;
    static_assert(sizeof(pmt_object_t) % 8 == 0, "objects are copied as 64-bit words");

    struct Buf {
        std::atomic<uint32_t> version{0}; ///< Odd while being written.
        std::atomic<int64_t> seq{0};
        std::atomic<int64_t> deviceTs{0};
        std::atomic<int32_t> count{0};
        std::array<std::atomic<uint64_t>, kMaxObjects * kWordsPerObject> words{};
    };

    std::array<Buf, 2> bufs_;
    int back_ = 1; ///< Buffer the writer fills next (writer thread only).
};

} // namespace pmt
