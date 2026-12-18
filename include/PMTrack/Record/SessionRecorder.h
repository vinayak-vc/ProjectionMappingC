/**
 * @file SessionRecorder.h
 * @brief Records the frames flowing through the tracker into a session folder (format v1).
 *
 * Writes two streams, "mono" (GRAY8, the IR frame) and "depth" (DEPTH_U16_MM), both zlib level 1, so
 * the lab tools and ReplayFrameSource read them like a rig recording. Compression happens on a
 * worker thread; the capture thread only copies the frame into a preallocated slot. If the queue is
 * full the frame is dropped and counted (the capture path is never blocked).
 *
 * Thread-safety: Submit() from one producer thread; Start()/Stop() from a control thread.
 */
#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "PMTrack/Pipeline/Frame.h"
#include "PMTrack/Record/Session.h"

namespace pmt {

class SessionRecorder {
public:
    static constexpr int kSlots = 24;

    SessionRecorder() = default;
    ~SessionRecorder();
    SessionRecorder(const SessionRecorder&) = delete;
    SessionRecorder& operator=(const SessionRecorder&) = delete;

    /** @brief Create the session folder and start the writer thread. */
    Result Start(const std::string& dir, int32_t width, int32_t height,
                 const std::string& calibrationJson);
    /** @brief Producer: queue a copy of @p f (never blocks, no allocation). */
    void Submit(const Frame& f) noexcept;
    /** @brief Drain the queue and finalise index.json (status "complete"). Idempotent. */
    Result Stop();

    int64_t framesWritten() const noexcept { return written_.load(); }
    int64_t queueDrops() const noexcept { return drops_.load(); }
    bool active() const noexcept { return active_.load(); }

private:
    struct Slot {
        int64_t seq = 0, deviceTs = 0, hostTs = 0;
        bool hasDepth = false, hasIr = false;
        std::vector<uint16_t> depth;
        std::vector<uint8_t> ir;
    };
    void WriterLoop();
    void Fail(const std::string& msg);

    SessionWriter writer_;
    int depthStream_ = 0, irStream_ = 1;
    int32_t w_ = 0, h_ = 0;
    std::vector<Slot> slots_;
    std::deque<int> free_, ready_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool stopping_ = false;
    std::thread thread_;
    std::atomic<bool> active_{false};
    std::atomic<int64_t> written_{0}, drops_{0};
    bool failed_ = false; ///< Writer thread only (read after join).
    std::string errorMsg_;
};

} // namespace pmt
