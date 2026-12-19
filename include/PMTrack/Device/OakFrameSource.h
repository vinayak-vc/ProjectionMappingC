/**
 * @file OakFrameSource.h
 * @brief Live OAK-D frame source (M2-01): loads the DepthAI plugin, adds the watchdog and the
 *        reconnect-with-backoff logic. No DepthAI types appear here.
 *
 * Spec string (pmt_config_t::replayPath is empty for live; the same options may be given as
 * "oak:fps=30,exp=8000,iso=400,dot=0,flood=0,mains=50,plugin=<path>,retries=0"):
 *   fps (default 30), exp (fixed exposure us, 0 auto, default 8000), iso (default 400),
 *   dot / flood (IR intensities 0..1, default 0 = off), mains (0/50/60, default 50), median (0/3/5/7, default 0), lrcheck (0/1, default 1), post (0/1 device post-filters, default 0),
 *   plugin (path of PMTrackOak.dll, default: next to the host executable/library via the OS search),
 *   retries (reconnect attempts before the source reports failure; 0 = keep trying, default 0).
 *
 * Behaviour:
 *  - Open() loads the plugin and opens the device once; failure is returned to the caller.
 *  - Read() waits for frames in short slices. No frame for 1 s => the link is declared lost
 *    (SetLinkListener(true)), the device is closed and reopened with backoff 0.5, 1, 2, 4, 5, 5... s.
 *    On success frames resume and the listener gets false. With @c retries > 0 the source gives up
 *    after that many consecutive failed attempts: Read() returns false and Failed() is true.
 *  - Close() unblocks a pending Read() within ~50 ms.
 *  - Frames dropped on the device or USB (gaps in the device sequence number) are counted.
 */
#pragma once

#include <atomic>
#include <functional>
#include <string>

#include "PMTrack/Device/OakPluginAbi.h"
#include "PMTrack/Pipeline/Frame.h"

namespace pmt {

/** @brief Parsed live-device options. */
struct OakOptions {
    int32_t fps = 30;
    int32_t exposureUs = 8000;
    int32_t iso = 400;
    float dotIntensity = 0.0f;   ///< IR dot projector 0..1.
    float floodIntensity = 0.0f; ///< IR flood light 0..1.
    int32_t mainsHz = 50;
    int32_t lrCheck = 1;     ///< Left-right check (0 off is faster, more outliers).
    int32_t postFilters = 0; ///< Device post-filters; on halves the frame rate at 1280x800 (measured 16 vs 30 fps).
    int32_t median = 0;      ///< Depth median filter kernel (0 off, 3, 5, 7); costs device time.
    std::string plugin;      ///< Empty = "PMTrackOak.dll" (".so"/".dylib" elsewhere) via the OS search path.
    int32_t retries = 0;     ///< 0 = reconnect forever.
    int32_t watchdogMs = 1000;
    int32_t backoffStartMs = 500;
    int32_t backoffMaxMs = 5000;

    /** @brief Parse "oak:..." or an empty string (defaults). */
    static Result Parse(const std::string& spec, OakOptions* out);
};

class OakFrameSource final : public IFrameSource {
public:
    /** @brief Produces the plugin function table (loads the library); injectable for tests. */
    using ApiLoader = std::function<Result(const std::string& pluginPath, pmt_oak_api_t* out)>;

    explicit OakFrameSource(OakOptions opt, ApiLoader loader = DefaultLoader());
    ~OakFrameSource() override;

    Result Open() override;
    void Close() noexcept override;
    int32_t Width() const override { return width_; }
    int32_t Height() const override { return height_; }
    bool Read(Frame& out) override;
    std::string Describe() const override;
    bool Failed() const noexcept override { return failed_.load(std::memory_order_acquire); }
    void SetLinkListener(std::function<void(bool)> fn) override { listener_ = std::move(fn); }

    /** @brief Frames missing from the device sequence (device/USB drops). */
    int64_t deviceDrops() const noexcept { return drops_.load(std::memory_order_relaxed); }
    /** @brief Number of times the link was lost and reopened. */
    int64_t reconnects() const noexcept { return reconnects_.load(std::memory_order_relaxed); }

    /** @brief Loader that opens PMTrackOak.dll / .so / .dylib. */
    static ApiLoader DefaultLoader();

private:
    Result OpenDevice();
    void CloseDevice() noexcept;
    bool SleepUnlessClosed(int32_t ms) const;
    void SetLost(bool lost);

    OakOptions opt_;
    ApiLoader loader_;
    pmt_oak_api_t api_{};
    bool apiLoaded_ = false;
    void* dev_ = nullptr;
    int32_t width_ = 0, height_ = 0;
    int64_t lastSeq_ = -1;
    int32_t backoffMs_ = 0;
    int32_t failedAttempts_ = 0;
    bool lost_ = false;
    int64_t seq_ = 0;
    std::function<void(bool)> listener_;
    std::atomic<bool> closed_{false}, failed_{false};
    std::atomic<int64_t> drops_{0}, reconnects_{0};
};

} // namespace pmt
