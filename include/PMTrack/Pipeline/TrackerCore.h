/**
 * @file TrackerCore.h
 * @brief The C++ object behind pmt_tracker_t: rig + catalogue state, capture and perception
 * threads, snapshots, stats and debug images.
 *
 * Threading: Start()/Stop()/ReloadRig() are serialised internally. Snapshot, stats, debug-image and
 * rig accessors are safe to call from any thread at any time while the object is alive. Two
 * internal threads run while started: capture (source -> ring) and perception (ring -> snapshot).
 * No heap allocation happens per frame after the first frames (all buffers are sized at Start()).
 */
#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "PMTrack/C_API/Types.h"
#include "PMTrack/Calib/ReadabilityMap.h"
#include "PMTrack/Catalog/Catalog.h"
#include "PMTrack/Pipeline/FrameRing.h"
#include "PMTrack/Pipeline/SnapshotBuffer.h"
#include "PMTrack/Pipeline/StatsCollector.h"

namespace pmt {

/** @brief A loaded rig profile with its derived frames (immutable, shared via shared_ptr). */
struct RigContext {
    RigProfile profile;
    TableFrame frame;
    ReadabilityMap readability;
    std::string cameraName; ///< Camera the frame/readability were derived from.

    /** @brief Load and derive; errors name the file and field. */
    static Result Load(const std::string& path, std::shared_ptr<const RigContext>* out);
};

class TrackerCore {
public:
    explicit TrackerCore(const pmt_config_t& cfg);
    ~TrackerCore();
    TrackerCore(const TrackerCore&) = delete;
    TrackerCore& operator=(const TrackerCore&) = delete;

    /** @brief Load the rig profile and catalogue named in the config (empty paths are skipped). */
    Result Init(pmt_status_t* status);
    /** @brief Reload the rig profile; the old one stays active on failure. */
    Result ReloadRig(pmt_status_t* status);
    /** @brief Current rig context, or null if none configured. */
    std::shared_ptr<const RigContext> rig() const;
    /** @brief Loaded catalogue, or null if none configured. */
    const Catalog* catalog() const noexcept { return catalog_.get(); }

    /** @brief Start capture + perception; see pmt_tracker_start. */
    Result Start(pmt_status_t* status);
    /** @brief Stop and join; idempotent. */
    void Stop();
    bool running() const noexcept { return running_.load(); }

    const SnapshotBuffer& snapshots() const noexcept { return snapshots_; }
    StatsReport Stats() const;
    /** @brief See pmt_tracker_copy_debug_image. */
    pmt_status_t CopyDebugImage(int32_t which, uint8_t* buf, size_t cap, int32_t* w, int32_t* h,
                                std::string* msg) const;

private:
    struct DebugSet {
        std::vector<uint8_t> depth, ir, height;
        int32_t w = 0, h = 0;
        bool valid = false, hasDepth = false, hasIr = false;
    };

    void CaptureLoop();
    void PerceptionLoop();
    void Process(const Frame& f);

    pmt_config_t cfg_;
    std::shared_ptr<const RigContext> rig_;
    mutable std::mutex rigMutex_;
    std::unique_ptr<Catalog> catalog_;

    std::mutex lifecycleMutex_;
    std::atomic<bool> running_{false};
    std::unique_ptr<IFrameSource> source_;
    std::unique_ptr<FrameRing> ring_;
    std::thread capture_, perception_;

    SnapshotBuffer snapshots_;
    StatsCollector stats_;
    int64_t publishSeq_ = 0; ///< Monotonic across restarts (perception thread / Stop only).
    int64_t runFrames_ = 0;  ///< Frames processed in this run.
    std::array<pmt_object_t, 3> objects_{};
    std::array<int, 3> lastState_{};

    mutable std::mutex debugMutex_;
    DebugSet debugPub_, debugScratch_;
};

} // namespace pmt
