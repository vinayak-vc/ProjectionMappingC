/**
 * @file SessionRecorder.cpp
 * @brief Asynchronous session recorder.
 */
#include "PMTrack/Record/SessionRecorder.h"

#include <chrono>
#include <cstring>

#include "PMTrack/Core/Log.h"

namespace pmt {

SessionRecorder::~SessionRecorder() {
    (void)Stop();
}

Result SessionRecorder::Start(const std::string& dir, int32_t width, int32_t height,
                              const std::string& calibrationJson) {
    if (active_.load())
        return Result::Fail("recording already active");
    SessionStream depth, mono;
    depth.name = "depth";
    mono.name = "mono";
    depth.socket = mono.socket = "CAM_B";
    depth.width = mono.width = width;
    depth.height = mono.height = height;
    depth.format = PixelFormat::DepthU16Mm;
    mono.format = PixelFormat::Gray8;
    Result r = writer_.Open(dir, {depth, mono}, calibrationJson, 1);
    if (!r)
        return r;
    w_ = width;
    h_ = height;
    const size_t n = static_cast<size_t>(width) * static_cast<size_t>(height);
    slots_.assign(kSlots, Slot{});
    free_.clear();
    ready_.clear();
    for (int i = 0; i < kSlots; ++i) {
        slots_[static_cast<size_t>(i)].depth.assign(n, 0);
        slots_[static_cast<size_t>(i)].ir.assign(n, 0);
        free_.push_back(i);
    }
    stopping_ = false;
    written_ = 0;
    drops_ = 0;
    failed_ = false;
    errorMsg_.clear();
    active_.store(true);
    thread_ = std::thread([this] { WriterLoop(); });
    return Result::Ok();
}

void SessionRecorder::Submit(const Frame& f) noexcept {
    if (!active_.load(std::memory_order_acquire))
        return;
    if (f.width != w_ || f.height != h_ || (!f.hasDepth && !f.hasIr))
        return;
    int idx = -1;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_)
            return;
        if (free_.empty()) {
            drops_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        idx = free_.front();
        free_.pop_front();
    }
    Slot& s = slots_[static_cast<size_t>(idx)];
    s.seq = f.seq;
    s.deviceTs = f.deviceTimestampUs;
    s.hostTs = f.hostTimestampUs;
    s.hasDepth = f.hasDepth;
    s.hasIr = f.hasIr;
    if (f.hasDepth)
        std::memcpy(s.depth.data(), f.depthMm.data(), s.depth.size() * sizeof(uint16_t));
    if (f.hasIr)
        std::memcpy(s.ir.data(), f.ir.data(), s.ir.size());
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ready_.push_back(idx);
    }
    cv_.notify_one();
}

void SessionRecorder::WriterLoop() {
    for (;;) {
        int idx = -1;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [&] { return !ready_.empty() || stopping_; });
            if (ready_.empty())
                return; // stopping and drained
            idx = ready_.front();
            ready_.pop_front();
        }
        Slot& s = slots_[static_cast<size_t>(idx)];
        const int64_t unixUs = std::chrono::duration_cast<std::chrono::microseconds>(
                                   std::chrono::system_clock::now().time_since_epoch())
                                   .count();
        if (!failed_) { // after a write error the remaining frames are discarded
            bool wrote = false;
            if (s.hasDepth) {
                Result r = writer_.WriteFrame(depthStream_, s.seq, s.deviceTs, s.hostTs, unixUs,
                                              reinterpret_cast<const uint8_t*>(s.depth.data()),
                                              s.depth.size() * sizeof(uint16_t));
                if (r)
                    wrote = true;
                else
                    Fail(r.message);
            }
            if (!failed_ && s.hasIr) {
                Result r = writer_.WriteFrame(irStream_, s.seq, s.deviceTs, s.hostTs, unixUs,
                                              s.ir.data(), s.ir.size());
                if (r)
                    wrote = true;
                else
                    Fail(r.message);
            }
            if (wrote)
                written_.fetch_add(1, std::memory_order_relaxed);
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            free_.push_back(idx);
        }
    }
}

void SessionRecorder::Fail(const std::string& msg) {
    failed_ = true;
    errorMsg_ = msg;
    if (log::Enabled(pmsdk::LogLevel::Error))
        log::Error("recording write error: " + msg);
}

Result SessionRecorder::Stop() {
    if (!active_.exchange(false))
        return Result::Ok();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable())
        thread_.join();
    Result r = writer_.Close(failed_ ? "incomplete" : "complete", failed_ ? "write_error" : "user");
    if (failed_)
        return Result::Fail("recording write error: " + errorMsg_);
    return r;
}

} // namespace pmt
