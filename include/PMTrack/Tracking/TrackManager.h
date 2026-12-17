/**
 * @file TrackManager.h
 * @brief Fusion and tracking (plan 3.5 "Fusion and tracking", M2-09): association, One-Euro filtering and
 *        the object state machine. Replaces the placeholder TrackAssigner.
 *
 * Inputs per perception frame: candidates of the depth channel (books, later molds) and of the card
 * channel (glyph cards), plus the arm occlusion zones of the depth channel. Either channel may be absent
 * in a frame (IR-only / depth-only frames): a track is only judged missing in frames where its own
 * channel ran. A card lying on a book is two independent tracks (different class/type; the book comes
 * from depth, the card from its glyph; the card channel already corrects the card pose for the book
 * height).
 *
 * Association: per track the pose predicted from its velocity; candidates must have the same class and
 * type (cards also the same instance id), lie within gateMm and gateDeg, greedy by distance. Unmatched
 * candidates start tracks (new ids, never reused).
 *
 * Filtering: One-Euro on x, y and theta (minCutoff is lowered while an object is PLACED). Theta is unwrapped against the filtered value (period 360 deg for
 * cards and molds, 180 deg for books) and wrapped into [0, period) on output.
 *
 * State machine (per track; "pose" = filtered pose):
 *   APPEARING  first appearFrames matched frames (a track lost in this state is dropped silently).

 *   MOVING     pose moved more than moveMm / moveDeg within moveWindowMs; from PLACED: the median of the last 3
 *              raw measurements left the pose by moveMm / placedExitDeg (outlier-proof; the filters restart there).
 *   SETTLING   still (below stillMm / stillDeg within moveWindowMs); stillness timer running.
 *   PLACED     still for settleMs AND pose std dev over the last settleMs < settleVarMm / settleVarDeg.
 *              On entering PLACED the filters restart at the mean of the raw measurements of that window (an
 *              averaged, noise-reduced start instead of the one-sample start of the filter).
 *              (Stillness is counted from the first sighting, so a card put down at rest is PLACED
 *              about settleMs after it appeared.)
 *   OCCLUDED   not seen, and an arm occlusion zone covers its last pose: pose held, grace occludedGraceMs.
 *   LIFTED     not seen and not covered (missToleranceFrames frames of tolerance), or the occlusion
 *              grace expired: pose held for liftedHoldMs, then
 *   REMOVED    reported in exactly one snapshot, then the track is deleted.
 *   A track seen again while OCCLUDED/LIFTED returns to PLACED if it was placed before and the pose is
 *   within the anchor, else to SETTLING; the filter restarts at the measurement. Same track id.
 *
 * Velocity: vx, vy are the One-Euro derivative estimates in mm/s (0 when PLACED/OCCLUDED/LIFTED).
 *
 * Thread-safety: single thread (the perception thread). No allocation after the first frames except
 * when the track count grows.
 */
#pragma once

#include <cstdint>
#include <vector>

#include "PMTrack/C_API/Types.h"
#include "PMTrack/Perception/ArmFilter.h"
#include "PMTrack/Perception/ObjectFit.h"
#include "PMTrack/Tracking/OneEuro.h"

namespace pmt {

struct TrackerConfig {
    // Association gates.
    double gateMm = 60.0, gateDeg = 30.0;
    // Filter (positions in mm, angles in degrees).
    OneEuroParams posFilter{1.0, 0.1, 3.0, 25.0}; ///< mm, mm/s (deadband above the speed-estimate noise of a 0.5 mm book).
    OneEuroParams angFilter{1.0, 0.1, 3.0, 15.0}; ///< deg, deg/s.
    // State machine.
    double placedCutoffScale = 0.3;       ///< While PLACED: slow low-pass (minCutoff scaled by this, no speed term) on the median of the last 3 raw measurements.
    double placedExitDeg = 3.0;           ///< ... and the median must move by moveMm / placedExitDeg to leave PLACED (depth angles are noisy at the far corners).
    int appearFrames = 3;
    double moveWindowMs = 100.0;          ///< Window of the "has the pose moved" test.
    double moveMm = 3.0, moveDeg = 2.0;   ///< Moved more than this within the window / since the anchor -> MOVING.
    double stillMm = 1.0, stillDeg = 1.0; ///< Moved less than this within the window -> SETTLING.
    double settleMs = 300.0;
    double settleVarMm = 1.0, settleVarDeg = 0.5;
    int missToleranceFrames = 3;          ///< Uncovered missing frames before LIFTED.
    double occludedGraceMs = 1500.0;
    double liftedHoldMs = 300.0;
    double occlusionMarginMm = 40.0;
};

class TrackManager {
public:
    explicit TrackManager(TrackerConfig cfg = {}) : cfg_(cfg) {}
    void Reset();

    /**
     * @brief Update with this frame's candidates.
     * @param haveDepth Depth path ran this frame (depthCands may be empty); @p zones then replaces the
     *        remembered occlusion zones.
     * @param haveCards Card channel ran this frame.
     * @param tsUs Device timestamp of the frame (us), strictly increasing.
     * @param out Receives at most @p capacity objects (ordered by track id); includes REMOVED ones once.
     * @return number of objects written.
     */
    int Update(const std::vector<ObjectCandidate>& depthCands, bool haveDepth,
               const std::vector<ObjectCandidate>& cardCands, bool haveCards,
               const std::vector<OcclusionZone>& zones, int64_t tsUs, pmt_object_t* out, int capacity);

    const TrackerConfig& config() const noexcept { return cfg_; }
    size_t trackCount() const noexcept { return tracks_.size(); }

private:
    struct Sample {
        int64_t ts;
        double x, y, th;       ///< Filtered pose.
        double rx, ry, rth;    ///< Raw measurement (theta unwrapped next to the filtered one).
    };
    struct Track {
        int id = 0;
        ObjectCandidate meta; ///< cls / typeId / instance / team / size / confidence of the last measurement.
        bool fromCards = false;
        pmt_state_t state = PMT_STATE_APPEARING;
        bool wasPlaced = false;       ///< Was PLACED before it got lost (restore on return).
        int age = 0, miss = 0, uncovered = 0; ///< miss: consecutive frames without a match; uncovered: ... without an arm zone over the pose.
        OneEuro fx, fy, fth;
        double x = 0, y = 0, th = 0;  ///< Filtered pose (th unwrapped).
        double vx = 0, vy = 0;
        int64_t lastTs = 0, lastSeenTs = 0, stillSinceTs = 0, lostSinceTs = 0;
        double ax = 0, ay = 0, ath = 0; ///< Anchor: pose when PLACED / when still began.
        std::vector<Sample> hist;
        bool dead = false;            ///< Drop at the end of the update (no REMOVED report).
        bool removedReported = false;
    };

    static double Period(pmt_class_t c) noexcept { return c == PMT_CLASS_BOOK ? 180.0 : 360.0; }
    void Measure(Track& t, const ObjectCandidate& c, int64_t ts);
    void Miss(Track& t, const std::vector<OcclusionZone>& zones, int64_t ts);
    bool Covered(const Track& t, const std::vector<OcclusionZone>& zones) const;
    void Classify(Track& t, int64_t ts);
    void SnapToWindowMean(Track& t, int64_t ts);
    bool WindowStable(const Track& t, int64_t ts) const;

    TrackerConfig cfg_;
    std::vector<Track> tracks_;
    std::vector<OcclusionZone> zones_;
    int nextId_ = 1;
};

} // namespace pmt
