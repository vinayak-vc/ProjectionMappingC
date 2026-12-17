/**
 * @file StatsCollector.cpp
 * @brief Sliding-window pipeline metrics.
 */
#include "PMTrack/Pipeline/StatsCollector.h"

#include <algorithm>

namespace pmt {

void StatsCollector::Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    depth_ = {};
    ir_ = {};
    n_ = 0;
    head_ = 0;
    seq_ = devTs_ = dropped_ = 0;
    deviceState_ = objects_ = 0;
}

void StatsCollector::Tick(Rate& r, int64_t nowUs) {
    if (r.windowStartUs == 0)
        r.windowStartUs = nowUs;
    ++r.count;
    const int64_t elapsed = nowUs - r.windowStartUs;
    if (elapsed >= 500000) {
        r.fps =
            static_cast<float>(static_cast<double>(r.count) * 1e6 / static_cast<double>(elapsed));
        r.windowStartUs = nowUs;
        r.count = 0;
    }
}

void StatsCollector::OnFrameArrived(bool depth, bool ir, int64_t hostNowUs) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (depth)
        Tick(depth_, hostNowUs);
    if (ir)
        Tick(ir_, hostNowUs);
}

void StatsCollector::OnProcessed(float perceptionMs, float latencyMs, int64_t seq,
                                 int64_t deviceTimestampUs, int32_t objectCount) {
    std::lock_guard<std::mutex> lock(mutex_);
    perception_[static_cast<size_t>(head_)] = perceptionMs;
    latency_[static_cast<size_t>(head_)] = latencyMs;
    head_ = (head_ + 1) % kWindow;
    n_ = std::min(n_ + 1, kWindow);
    seq_ = seq;
    devTs_ = deviceTimestampUs;
    objects_ = objectCount;
}

void StatsCollector::SetDropped(int64_t dropped) {
    std::lock_guard<std::mutex> lock(mutex_);
    dropped_ = dropped;
}

void StatsCollector::SetDeviceState(int32_t state) {
    std::lock_guard<std::mutex> lock(mutex_);
    deviceState_ = state;
}

float StatsCollector::Percentile(const std::array<float, kWindow>& src, int n, float p) {
    if (n <= 0)
        return 0.0f;
    std::array<float, kWindow> tmp = src; // stack copy, no heap
    const int k = std::min(n - 1, static_cast<int>(p * static_cast<float>(n - 1) + 0.5f));
    std::nth_element(tmp.begin(), tmp.begin() + k, tmp.begin() + n);
    return tmp[static_cast<size_t>(k)];
}

StatsReport StatsCollector::Report(int64_t hostNowUs) const {
    std::lock_guard<std::mutex> lock(mutex_);
    StatsReport r;
    r.seq = seq_;
    r.deviceTimestampUs = devTs_;
    r.perceptionP50Ms = Percentile(perception_, n_, 0.5f);
    r.perceptionP95Ms = Percentile(perception_, n_, 0.95f);
    r.latencyP50Ms = Percentile(latency_, n_, 0.5f);
    r.latencyP95Ms = Percentile(latency_, n_, 0.95f);
    auto age = [&](const Rate& s) {
        return (s.windowStartUs != 0 && hostNowUs - s.windowStartUs > 2000000) ? 0.0f : s.fps;
    };
    r.depthFps = age(depth_);
    r.irFps = age(ir_);
    r.droppedFrames = static_cast<int32_t>(std::min<int64_t>(dropped_, INT32_MAX));
    r.deviceState = deviceState_;
    r.objectCount = objects_;
    return r;
}

} // namespace pmt
