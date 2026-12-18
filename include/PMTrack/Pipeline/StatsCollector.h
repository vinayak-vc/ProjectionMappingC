/**
 * @file StatsCollector.h
 * @brief Pipeline metrics: fps per stream, perception time and latency percentiles, drops.
 *
 * Thread-safety: all methods lock an internal mutex (held briefly); no allocation after
 * construction. Percentiles are over a sliding window of the last kWindow samples.
 */
#pragma once

#include <array>
#include <cstdint>
#include <mutex>

#include "PMTrack/C_API/Types.h"

namespace pmt {

/** @brief Extended statistics (mirrors pmt_stats_ex_t). */
struct StatsReport {
    int64_t seq = 0, deviceTimestampUs = 0;
    float perceptionP50Ms = 0, perceptionP95Ms = 0, latencyP50Ms = 0, latencyP95Ms = 0;
    float depthFps = 0, irFps = 0;
    int32_t droppedFrames = 0, deviceState = 0, objectCount = 0;
    float calibDriftMm = -1.0f; ///< C6 corner-marker drift (mm); < 0 = not measured yet. Filled by TrackerCore.
    int32_t calibFlags = 0;     ///< PMT_STATS_FLAG_* bits. Filled by TrackerCore.
};

class StatsCollector {
public:
    static constexpr int kWindow = 256;

    /** @brief Clear everything (start of a run). */
    void Reset();
    /** @brief Capture thread: a frame with the given streams arrived. */
    void OnFrameArrived(bool depth, bool ir, int64_t hostNowUs);
    /** @brief Perception thread: a frame was processed and a snapshot published. */
    void OnProcessed(float perceptionMs, float latencyMs, int64_t seq, int64_t deviceTimestampUs,
                     int32_t objectCount);
    void SetDropped(int64_t dropped);
    void SetDeviceState(int32_t state);
    /** @brief Current report; @p hostNowUs is used to age the fps estimates. */
    StatsReport Report(int64_t hostNowUs) const;

private:
    struct Rate {
        int64_t windowStartUs = 0;
        int32_t count = 0;
        float fps = 0;
    };
    static void Tick(Rate& r, int64_t nowUs);
    static float Percentile(const std::array<float, kWindow>& src, int n, float p);

    mutable std::mutex mutex_;
    mutable Rate depth_, ir_;
    std::array<float, kWindow> perception_{}, latency_{};
    int n_ = 0, head_ = 0;
    int64_t seq_ = 0, devTs_ = 0, dropped_ = 0;
    int32_t deviceState_ = 0, objects_ = 0;
};

} // namespace pmt
