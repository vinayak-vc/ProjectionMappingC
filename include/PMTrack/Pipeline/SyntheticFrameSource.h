/**
 * @file SyntheticFrameSource.h
 * @brief Deterministic generated depth/IR frames at N fps with device timestamps (no camera
 * needed).
 *
 * The scene is a flat table at 1200 mm with three boxes moving on fixed paths (heights 30/45/60
 * mm); contents depend only on the frame sequence number, so runs are reproducible. Timestamps are
 * seq * period (device clock starts at 0); the host mapping adds the Open() time.
 */
#pragma once

#include <condition_variable>
#include <mutex>

#include "PMTrack/Pipeline/Frame.h"

namespace pmt {

/** @brief Options for SyntheticFrameSource; Parse() reads "synthetic:fps=60,w=64,h=48,irEvery=2".
 */
struct SyntheticOptions {
    int32_t width = 320, height = 200;
    double fps = 30.0;
    int32_t depthEvery = 1; ///< Depth present on every Nth frame.
    int32_t irEvery = 1;    ///< IR present on every Nth frame.

    /** @brief Parse "synthetic:" plus optional comma-separated key=value options. */
    static Result Parse(const std::string& spec, SyntheticOptions* out);
};

/** @brief Frame source generating a deterministic synthetic scene. */
class SyntheticFrameSource final : public IFrameSource {
public:
    explicit SyntheticFrameSource(SyntheticOptions opt) : opt_(opt) {}
    Result Open() override;
    void Close() noexcept override;
    int32_t Width() const override { return opt_.width; }
    int32_t Height() const override { return opt_.height; }
    bool Read(Frame& out) override;
    std::string Describe() const override;

    /** @brief Table (background) depth of the synthetic scene in mm. */
    static constexpr uint16_t kTableDepthMm = 1200;

private:
    SyntheticOptions opt_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool closed_ = true;
    int64_t seq_ = 0;
    int64_t startHostUs_ = 0;
    int64_t periodUs_ = 33333;
};

} // namespace pmt
