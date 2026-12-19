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
#include <functional>
#include <memory>
#include <mutex>
#include <map>
#include <thread>
#include <vector>

#include "PMTrack/C_API/Types.h"
#include "PMTrack/Calib/ReadabilityMap.h"
#include "PMTrack/Catalog/Catalog.h"
#include "PMTrack/Perception/DepthPerception.h"
#include "PMTrack/Perception/CardChannel.h"
#include "PMTrack/Perception/SilhouetteChannel.h"
#include "PMTrack/Pipeline/FrameRing.h"
#include "PMTrack/Pipeline/HealthMonitor.h"
#include "PMTrack/Pipeline/SnapshotBuffer.h"
#include "PMTrack/Pipeline/StatsCollector.h"
#include "PMTrack/Record/SessionRecorder.h"
#include "PMTrack/Tracking/TrackManager.h"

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
    /** @brief Reload the catalogue from the configured cataloguePath; the old one stays active on failure.
     *         The perception path is rebuilt on the next frame (tracks restart). */
    Result ReloadCatalog(pmt_status_t* status);
    /** @brief Loaded catalogue (shared: stays valid across a reload), or null if none configured. */
    std::shared_ptr<const Catalog> catalog() const;

    /** @brief Called on the perception thread right after each snapshot is published. */
    using SnapshotObserver = std::function<void(int64_t seq, int64_t deviceTimestampUs,
                                                const pmt_object_t* objects, int32_t count)>;
    /** @brief Install (or clear) the observer; only while the tracker is stopped. */
    void SetSnapshotObserver(SnapshotObserver cb) { observer_ = std::move(cb); }

    /** @brief Start capture + perception; see pmt_tracker_start. */
    Result Start(pmt_status_t* status);
    /** @brief Stop and join; idempotent. */
    void Stop();
    bool running() const noexcept { return running_.load(); }

    /**
     * @brief Start recording the frames seen by the pipeline into a new session folder (needs a
     *        started tracker). See SessionRecorder.
     */
    Result StartRecording(const std::string& dir, pmt_status_t* status);
    /** @brief Finish the recording (drains the writer queue). Ok if none was active. */
    Result StopRecording(pmt_status_t* status);

    /** @brief What the depth path found in the latest processed depth frame (copy; any thread). */
    struct PerceptionSummary {
        bool valid = false;               ///< False until a depth frame went through the real depth path.
        int64_t deviceTimestampUs = 0;
        int blobCount = 0, candidateCount = 0, unclassifiedCount = 0;
        double depthMs = 0.0;             ///< DepthChannel time of that frame.
        double projectMs = 0.0, filterMs = 0.0, blobMs = 0.0; ///< ... split by stage.
        std::vector<OcclusionZone> zones; ///< Arm/hand occlusion zones (table mm) for the tracker.
        std::vector<DepthBlob> blobs;     ///< All blobs, for diagnostics and tests.
        // Card channel (M2-07), of the latest IR frame that went through it.
        bool cardsValid = false;
        int cardCount = 0, markersSeen = 0, rejectedSize = 0, rejectedUnknown = 0;
        double cardMs = 0.0;
        bool cardFullFrame = false;
        std::vector<MarkerPose> cornerMarkers; ///< Reserved ids 46..49 (C6 health check input).
    };
    PerceptionSummary LastPerception() const;

    /** @brief Result of the C6 health check (corner-marker drift vs the rig profile). */
    struct DriftReport {
        float driftMm = -1.0f;   ///< Largest distance between a detected and an expected marker centre (mm).
        int markersUsed = 0;     ///< Corner markers that contributed.
        bool flagged = false;    ///< driftMm > PMT_CALIB_DRIFT_THRESHOLD_MM.
    };
    /**
     * @brief Compare the corner markers (ids 46..49) detected since the start (mean of the last few
     *        sightings, none older than 30 s of device time) with rig.table.cornerMarkersMm.
     *        Updates the stats flag; logs a warning when the drift exceeds the threshold.
     * @return failure (status PMT_ERROR_CALIBRATION without a rig / expected positions,
     *         PMT_ERROR_DEVICE while no corner marker has been seen).
     */
    Result HealthCheck(DriftReport* out, pmt_status_t* status);

    const SnapshotBuffer& snapshots() const noexcept { return snapshots_; }

    /**
     * @brief Exact outline of an object of the latest snapshot (SKIN-01): counter-clockwise polygon in the local
     *        frame of the object's reported pose (origin x/y, +X along theta), mm. Any thread.
     * @param version Receives a number that changes whenever this outline changes (never 0). Optional.
     * @return false when the object has no outline (or is not in the latest snapshot).
     */
    bool GetOutline(int trackId, std::vector<Vec2>* points, uint32_t* version) const;
    StatsReport Stats() const;
    /** @brief Thresholds of the health flags (LowDepth, Overload); call before Start(). Tests and tools only. */
    void SetHealthConfig(const HealthConfig& cfg) { health_.Configure(cfg); }
    /** @brief Depth tunables used when the depth path is (re)built; call before Start(). Service and tools. */
    void SetDepthConfig(const DepthConfig& cfg) { depthCfg_ = cfg; }
    /**
     * @brief Camera-image detection of generic objects (SilhouetteChannel); call before Start(). When enabled
     *        and the catalogue holds cfg.typeId, its candidates replace the depth ones of that type.
     */
    void SetSilhouette(bool enabled, const SilhouetteConfig& cfg = {}) {
        silEnabled_ = enabled;
        silCfg_ = cfg;
    }
    /** @brief Frames whose glyph detection was skipped because perception was overloaded (this run). */
    int64_t cardFramesSkipped() const noexcept { return cardFramesSkipped_.load(); }
    /** @brief See pmt_tracker_copy_debug_image. */
    pmt_status_t CopyDebugImage(int32_t which, uint8_t* buf, size_t cap, int32_t* w, int32_t* h,
                                std::string* msg) const;

private:
    struct DebugSet {
        std::vector<uint8_t> depth, ir, height;
        int32_t w = 0, h = 0;   ///< Depth/IR image size.
        int32_t hw = 0, hh = 0; ///< Height image size (the table grid in the real depth path).
        bool valid = false, hasDepth = false, hasIr = false;
    };

    void CaptureLoop();
    void CheckFinished();
    Result StopRecordingLocked();
    void PerceptionLoop();
    void Process(const Frame& f);
    bool EnsurePerception(int32_t fw, int32_t fh);
    void ProcessRealPath(const Frame& f);
    void ProcessPlaceholder(const Frame& f);
    void PublishObjects(const Frame& f);
    Result EvalDrift(DriftReport* out, pmt_status_t* status) const;
    void AutoCheckDrift();

    pmt_config_t cfg_;
    std::shared_ptr<const RigContext> rig_;
    mutable std::mutex rigMutex_;
    std::shared_ptr<const Catalog> catalog_;
    mutable std::mutex catalogMutex_;
    std::atomic<int> catalogGen_{0};
    int percCatalogGen_ = -1;                      ///< Perception thread: generation the depth/card path was built with.
    std::shared_ptr<const Catalog> percCatalog_;   ///< ... and the catalogue it points into.

    std::mutex lifecycleMutex_;
    std::atomic<bool> running_{false};
    std::unique_ptr<IFrameSource> source_;
    std::unique_ptr<FrameRing> ring_;
    std::thread capture_, perception_;
    std::atomic<int64_t> captured_{0}, processed_{0};
    std::atomic<bool> sourceEnded_{false}, sourceFailed_{false};
    std::mutex recMutex_;
    std::shared_ptr<SessionRecorder> recorder_;

    SnapshotObserver observer_;
    SnapshotBuffer snapshots_;
    StatsCollector stats_;
    int64_t publishSeq_ = 0; ///< Monotonic across restarts (perception thread / Stop only).
    int64_t runFrames_ = 0;  ///< Frames processed in this run.
    std::array<pmt_object_t, SnapshotBuffer::kMaxObjects> objects_{};
    int objectCount_ = 0;
    std::array<int, 3> lastState_{};
    // Real depth path (perception thread only, except summary_).
    std::unique_ptr<DepthPerception> perc_;
    std::shared_ptr<const RigContext> percRig_;
    bool percFailedLogged_ = false;
    std::unique_ptr<CardChannel> cards_;
    bool silEnabled_ = false;                    ///< See SetSilhouette.
    SilhouetteConfig silCfg_;
    std::unique_ptr<SilhouetteChannel> sil_;
    std::vector<ObjectCandidate> silCands_, fusedCands_;
    int silStaleFrames_ = 1000;                  ///< Frames since silCands_ came from an IR image.
    TrackManager tracker_;
    // Outlines of the latest snapshot, keyed by track id (written by the perception thread under outlineMutex_).
    struct OutlineEntry {
        uint32_t version = 0;
        std::vector<Vec2> points;
    };
    mutable std::mutex outlineMutex_;
    std::map<int, OutlineEntry> outlines_;
    void PublishOutlines();
    CardFrame cframe_;
    std::map<int, int> trackStates_;
    PerceptionFrame pframe_;
    mutable std::mutex summaryMutex_;
    PerceptionSummary summary_;
    // C6 corner-marker memory (guarded by summaryMutex_): last kObs sightings per id 46..49.
    static constexpr int kObs = 8;
    struct CornerObs {
        std::array<Vec2, kObs> pos{};
        int n = 0, head = 0;
        int64_t lastTsUs = 0;
    };
    std::array<CornerObs, 4> corners_{};
    int64_t latestCornerTsUs_ = 0;
    int driftEvery_ = 0;                          ///< Perception thread: frames since the last automatic evaluation.
    std::atomic<int> driftState_{0};              ///< 0 unknown, 1 ok, 2 drift flagged.
    std::atomic<float> driftMm_{-1.0f};
    DepthConfig depthCfg_;                        ///< See SetDepthConfig.
    HealthMonitor health_;                        ///< LowDepth / Overload flags (perception thread writes).
    std::atomic<int64_t> cardFramesSkipped_{0};   ///< Frames whose glyph detection was skipped under overload.

    mutable std::mutex debugMutex_;
    DebugSet debugPub_, debugScratch_;
};

} // namespace pmt
