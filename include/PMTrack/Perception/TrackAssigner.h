/**
 * @file TrackAssigner.h
 * @brief Minimal placeholder tracker: stable track ids and a basic state machine for object
 *        candidates, until the real fusion/tracker (M2-07, one-Euro filter, 300 ms settle rule) exists.
 *
 * Association is greedy nearest neighbour within gateMm on (class, typeId). States: APPEARING for the
 * first appearFrames frames, MOVING when the pose leaves a 3 mm / 2 deg anchor, SETTLING while still
 * for less than settleMs, PLACED after that. A track that disappears under an occlusion zone is held
 * as OCCLUDED (last pose) for occludedHoldMs; otherwise it is dropped. No smoothing is applied.
 *
 * Thread-safety: single thread (the perception thread).
 */
#pragma once

#include <vector>

#include "PMTrack/Perception/ArmFilter.h"
#include "PMTrack/Perception/ObjectFit.h"

namespace pmt {

class TrackAssigner {
public:
    struct Config {
        double gateMm = 60.0;
        int appearFrames = 3;
        double anchorMm = 3.0, anchorDeg = 2.0;
        double settleMs = 300.0;
        double occludedHoldMs = 1500.0;
        double occlusionMarginMm = 40.0;
    };

    explicit TrackAssigner(Config cfg = {}) : cfg_(cfg) {}
    void Reset();

    /**
     * @brief Update with this frame's candidates and zones.
     * @param out Receives at most @p capacity objects (ordered by track id).
     * @return number of objects written.
     */
    int Update(const std::vector<ObjectCandidate>& cands, const std::vector<OcclusionZone>& zones,
               int64_t deviceTsUs, pmt_object_t* out, int capacity);

private:
    struct Track {
        int id = 0;
        ObjectCandidate last;
        int age = 0;
        pmt_state_t state = PMT_STATE_APPEARING;
        int64_t lastSeenUs = 0, stillSinceUs = 0, prevTsUs = 0;
        double anchorX = 0, anchorY = 0, anchorTheta = 0;
        double vx = 0, vy = 0;
        double sx = 0, sy = 0, sth = 0; ///< Smoothed pose (output).
    };

    Config cfg_;
    std::vector<Track> tracks_;
    int nextId_ = 1;
};

} // namespace pmt
