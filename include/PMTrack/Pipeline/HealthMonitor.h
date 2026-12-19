/**
 * @file HealthMonitor.h
 * @brief Operating-health flags of the tracker (plan section 8): sunlight/IR flooding and perception overload.
 *
 * Overload handling is disabled for lossless (offline) sources so replays stay deterministic.
 * Pure logic, no clock and no threads, so it is unit-testable: the perception thread feeds it one value per
 * frame and reads the decisions back.
 *  - LowDepth: the share of play-area cells with depth data, smoothed (EMA), drops below `lowDepthSet`
 *    (default 0.60); cleared above `lowDepthClear` (0.70). Typical cause: sunlight or IR flooding.
 *  - Overload: the p95 perception time exceeds `overloadBudgetMs`. While overloaded the card (glyph)
 *    detection runs on every second frame (SkipCardsThisFrame); the depth channel keeps running. Cleared when
 *    p95 is below `overloadClearFactor * budget`, but not before `minDwellFrames` have passed (no flapping).
 * Flags are PMT_STATS_FLAG_LOW_DEPTH and PMT_STATS_FLAG_OVERLOAD.
 *
 * Thread-safety: mutating calls from the perception thread only; Flags() may be read from any thread.
 */
#pragma once

#include <atomic>
#include <cstdint>

#include "PMTrack/C_API/Types.h"

namespace pmt {

struct HealthConfig {
    double lowDepthSet = 0.60, lowDepthClear = 0.70;
    double emaAlpha = 0.1;           ///< Per depth frame.
    int minDepthFrames = 15;         ///< Frames before the depth ratio can raise the flag.
    double overloadBudgetMs = 28.0;  ///< p95 perception budget (30 fps = 33 ms per frame).
    double overloadClearFactor = 0.8;
    int evalEveryFrames = 15;
    int minSamples = 30;             ///< Frames before p95 is trusted.
    int minDwellFrames = 150;        ///< Minimum frames in the overloaded state.
};

class HealthMonitor {
public:
    explicit HealthMonitor(HealthConfig cfg = {}) : cfg_(cfg) {}
    /** @brief Replace the thresholds (before the tracker starts; resets the state). */
    void Configure(const HealthConfig& cfg) {
        cfg_ = cfg;
        Reset();
    }
    void Reset() {
        ema_ = 1.0;
        depthFrames_ = 0;
        overloadedSince_ = 0;
        flags_.store(0, std::memory_order_relaxed);
    }
    /** @brief Share of play-area cells with data in this frame (0..1). Returns true if LowDepth changed. */
    bool OnDepthRatio(double ratio) {
        ema_ = depthFrames_ == 0 ? ratio : (1.0 - cfg_.emaAlpha) * ema_ + cfg_.emaAlpha * ratio;
        ++depthFrames_;
        const bool was = LowDepth();
        if (!was && depthFrames_ >= cfg_.minDepthFrames && ema_ < cfg_.lowDepthSet)
            Set(PMT_STATS_FLAG_LOW_DEPTH, true);
        else if (was && ema_ > cfg_.lowDepthClear)
            Set(PMT_STATS_FLAG_LOW_DEPTH, false);
        return was != LowDepth();
    }
    /**
     * @brief Turn the overload degrade off for sources without a real-time deadline (offline replay at full speed):
     * its decision depends on machine timing, which would make the replay output non-deterministic.
     */
    void SetOverloadEnabled(bool on) noexcept { overloadEnabled_ = on; }
    bool ShouldEvaluate(int64_t frame) const noexcept { return frame > 0 && frame % cfg_.evalEveryFrames == 0; }
    /** @brief Evaluate the overload state with the current p95 (ms). Returns true if Overloaded changed. */
    bool EvaluateOverload(int64_t frame, double p95Ms) {
        if (!overloadEnabled_ || frame < cfg_.minSamples)
            return false;
        const bool was = Overloaded();
        if (!was && p95Ms > cfg_.overloadBudgetMs) {
            overloadedSince_ = frame;
            Set(PMT_STATS_FLAG_OVERLOAD, true);
        } else if (was && frame - overloadedSince_ >= cfg_.minDwellFrames &&
                   p95Ms < cfg_.overloadClearFactor * cfg_.overloadBudgetMs) {
            Set(PMT_STATS_FLAG_OVERLOAD, false);
        }
        return was != Overloaded();
    }
    /** @brief While overloaded, glyph detection runs on every second frame only. */
    bool SkipCardsThisFrame(int64_t frame) const noexcept { return Overloaded() && (frame & 1) != 0; }

    bool LowDepth() const noexcept { return (Flags() & PMT_STATS_FLAG_LOW_DEPTH) != 0; }
    bool Overloaded() const noexcept { return (Flags() & PMT_STATS_FLAG_OVERLOAD) != 0; }
    int32_t Flags() const noexcept { return flags_.load(std::memory_order_relaxed); }
    double depthRatio() const noexcept { return ema_; }
    const HealthConfig& config() const noexcept { return cfg_; }

private:
    void Set(int32_t bit, bool on) {
        const int32_t cur = flags_.load(std::memory_order_relaxed);
        flags_.store(on ? (cur | bit) : (cur & ~bit), std::memory_order_relaxed);
    }
    HealthConfig cfg_;
    bool overloadEnabled_ = true;
    double ema_ = 1.0;
    int depthFrames_ = 0;
    int64_t overloadedSince_ = 0;
    std::atomic<int32_t> flags_{0};
};

} // namespace pmt
