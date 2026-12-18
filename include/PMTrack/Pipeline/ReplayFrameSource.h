/**
 * @file ReplayFrameSource.h
 * @brief Plays a recorded session (format v1) through the normal pipeline.
 *
 * Spec string (the pmt_config_t::replayPath): `<session dir>` optionally followed by `?` and comma
 * separated options: `fast` (as fast as possible, lossless, deterministic), `speed=2` (timed replay
 * speed factor, default 1), `loop` (restart at the end, timestamps keep increasing). A `?` cannot
 * occur in a Windows path, so the split is unambiguous.
 *
 * Frames: the depth stream (DEPTH_U16_MM) is the master; the first GRAY8 stream (prefer "mono") is
 * attached as IR when the sequence numbers match (depth is rectified CAM_B, mono is the raw CAM_B
 * image: they are paired for the debug view, not geometrically aligned). IR-only frames are emitted
 * for sequence numbers without depth. Colour is not used by the tracker and is skipped.
 *
 * Timestamps: Frame::deviceTimestampUs = recorded device_ts_us minus that of the first emitted frame
 * (so replays start at 0), Frame::seq counts emitted frames from 1. Timed replay sleeps until
 * start + delta/speed (hostTimestampUs is that due time); fast replay uses the read time.
 *
 * Thread-safety: as IFrameSource (one reader thread; Close() from any thread).
 */
#pragma once

#include <condition_variable>
#include <memory>
#include <mutex>
#include <vector>

#include "PMTrack/Pipeline/Frame.h"
#include "PMTrack/Record/Session.h"

namespace pmt {

/** @brief Parsed replay options. */
struct ReplayOptions {
    std::string dir;
    bool fast = false;
    double speed = 1.0;
    bool loop = false;

    /** @brief Parse "<dir>[?fast,speed=2,loop]". */
    static Result Parse(const std::string& spec, ReplayOptions* out);
};

class ReplayFrameSource final : public IFrameSource {
public:
    explicit ReplayFrameSource(ReplayOptions opt);
    ~ReplayFrameSource() override;
    Result Open() override;
    void Close() noexcept override;
    int32_t Width() const override { return width_; }
    int32_t Height() const override { return height_; }
    bool Read(Frame& out) override;
    std::string Describe() const override;
    bool Lossless() const override { return opt_.fast; }

    /** @brief Frames in one pass of the session (valid after Open()). */
    size_t frameCount() const noexcept { return pairs_.size(); }
    /** @brief Payloads whose CRC did not match (logged, still delivered). */
    int64_t crcErrors() const noexcept { return crcErrors_; }
    /** @brief The opened session (valid after Open()), e.g. for its calibration. */
    const SessionReader& session() const noexcept { return reader_; }

private:
    struct Pair {
        int64_t depthRow = -1, irRow = -1;
        int64_t deviceTsUs = 0;
    };

    ReplayOptions opt_;
    SessionReader reader_;
    int depthStream_ = -1, irStream_ = -1;
    int32_t width_ = 0, height_ = 0;
    std::vector<Pair> pairs_;
    size_t next_ = 0;
    int64_t seq_ = 0;
    int64_t baseTsUs_ = 0;   ///< Device ts of the first frame of the current pass.
    int64_t passOffsetUs_ = 0; ///< Added after each completed pass (loop).
    int64_t startHostUs_ = 0;
    int64_t crcErrors_ = 0;
    std::vector<uint8_t> scratch_;

    std::mutex mutex_;
    std::condition_variable cv_;
    bool closed_ = true;
};

} // namespace pmt
