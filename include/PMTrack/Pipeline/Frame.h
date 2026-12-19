/**
 * @file Frame.h
 * @brief Frame buffer and the frame-source interface (device, replay or synthetic).
 */
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "PMTrack/Core/Result.h"

namespace pmt {

/** @brief One captured frame: depth (mm, 0 = invalid) and/or IR (8-bit). Buffers are preallocated.
 */
struct Frame {
    int64_t seq = 0;               ///< Source sequence number (1-based, per Open()).
    int64_t deviceTimestampUs = 0; ///< Device clock (us).
    int64_t hostTimestampUs = 0;   ///< Device timestamp mapped to the host steady clock (us).
    int32_t width = 0, height = 0;
    bool hasDepth = false, hasIr = false;
    std::vector<uint16_t> depthMm;
    std::vector<uint8_t> ir;

    /** @brief Allocate buffers for w x h (the only allocation; done before streaming). */
    void Allocate(int32_t w, int32_t h) {
        width = w;
        height = h;
        depthMm.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 0);
        ir.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 0);
    }
};

/** @brief Host steady-clock time in microseconds. */
int64_t SteadyNowUs() noexcept;

/**
 * @brief Producer of frames. Thread-safety: Read() is called from one capture thread; Close() may
 * be called from any thread and must unblock a pending Read().
 */
class IFrameSource {
public:
    virtual ~IFrameSource() = default;
    /** @brief Prepare the source (open device / file). */
    virtual Result Open() = 0;
    /** @brief Stop; unblocks Read(). Idempotent, thread-safe. */
    virtual void Close() noexcept = 0;
    virtual int32_t Width() const = 0;
    virtual int32_t Height() const = 0;
    /**
     * @brief Block until the next frame and write it into @p out (already allocated Width x Height;
     *        must not allocate).
     * @return false once closed.
     */
    virtual bool Read(Frame& out) = 0;
    /** @brief Short description for logs. */
    virtual std::string Describe() const = 0;
    /**
     * @brief True if the pipeline must not drop frames from this source (offline replay at full
     *        speed): the capture thread then waits for a free ring slot. Default false (live).
     */
    virtual bool Lossless() const { return false; }
    /**
     * @brief True if Read() returned false because the source failed (device lost / unrecoverable read
     *        error) rather than ended or was closed. The tracker then reports deviceState 3.
     */
    virtual bool Failed() const noexcept { return false; }
    /**
     * @brief Live sources call this (from the capture thread) with true when the link to the device is
     *        lost and false when it is back, so the tracker can report deviceState 3 while it
     *        reconnects. Set before Read() starts; default: sources that cannot reconnect ignore it.
     */
    virtual void SetLinkListener(std::function<void(bool lost)> /*listener*/) {}
};

} // namespace pmt
