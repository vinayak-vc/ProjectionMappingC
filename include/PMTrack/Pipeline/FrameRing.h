/**
 * @file FrameRing.h
 * @brief Fixed 3-slot, drop-oldest frame ring between the capture and perception threads.
 *
 * Single producer, single consumer. Slots are preallocated; no allocation after construction.
 * Producer: BeginWrite() -> fill -> CommitWrite() (or AbortWrite()). When all slots hold unread
 * frames, BeginWrite() reuses the oldest one and counts a drop. Consumer: WaitRead() returns the
 * oldest unread frame (blocking), ReleaseRead() frees it. Shutdown() wakes everyone.
 */
#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>

#include "PMTrack/Pipeline/Frame.h"

namespace pmt {

class FrameRing {
public:
    static constexpr int kSlots = 3;

    /** @brief Allocates all slots for w x h frames. */
    FrameRing(int32_t w, int32_t h);

    /**
     * @brief Lossless mode (offline replay): BeginWrite() waits for a free slot instead of dropping
     *        the oldest frame. Set before streaming starts.
     */
    void SetLossless(bool on) noexcept { lossless_ = on; }

    /** @brief Producer: a slot to fill, or null after Shutdown(). Never blocks unless lossless. */
    Frame* BeginWrite();
    /** @brief Producer: publish the slot returned by BeginWrite(). */
    void CommitWrite(Frame* f);
    /** @brief Producer: give the slot back unpublished. */
    void AbortWrite(Frame* f);

    /** @brief Consumer: oldest unread frame; blocks until available. Null after Shutdown() once
     * empty. */
    Frame* WaitRead();
    /** @brief Consumer: non-blocking variant; null if no frame is ready. */
    Frame* TryRead();
    /** @brief Consumer: free the slot returned by WaitRead()/TryRead(). */
    void ReleaseRead(Frame* f);

    /** @brief Wake all waiters; subsequent BeginWrite() returns null. */
    void Shutdown();

    /** @brief Frames dropped because the consumer fell behind. */
    int64_t dropped() const noexcept { return dropped_.load(std::memory_order_relaxed); }
    /** @brief Frames currently waiting to be read. */
    int queued() const;

private:
    enum class State { Free, Writing, Ready, Reading };
    int IndexOf(const Frame* f) const;

    std::array<Frame, kSlots> frames_;
    std::array<State, kSlots> state_{};
    std::array<int, kSlots> order_{}; ///< Ready slots, oldest first.
    int readyCount_ = 0;
    bool shutdown_ = false;
    bool lossless_ = false;
    std::atomic<int64_t> dropped_{0};
    mutable std::mutex mutex_;
    std::condition_variable cv_, slotCv_;
};

} // namespace pmt
