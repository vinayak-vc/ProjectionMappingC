/**
 * @file TrackAssigner.cpp
 */
#include "PMTrack/Perception/TrackAssigner.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace pmt {

namespace {
double AngleDiff180(double a, double b) {
    double d = std::fmod(a - b, 180.0);
    if (d < -90.0)
        d += 180.0;
    if (d > 90.0)
        d -= 180.0;
    return std::fabs(d);
}
} // namespace

void TrackAssigner::Reset() {
    tracks_.clear();
    nextId_ = 1;
}

int TrackAssigner::Update(const std::vector<ObjectCandidate>& cands, const std::vector<OcclusionZone>& zones,
                          int64_t ts, pmt_object_t* out, int capacity) {
    // Greedy association by distance.
    struct Pair {
        double d;
        size_t t, c;
    };
    std::vector<Pair> pairs;
    for (size_t t = 0; t < tracks_.size(); ++t) {
        for (size_t c = 0; c < cands.size(); ++c) {
            if (tracks_[t].last.cls != cands[c].cls || tracks_[t].last.typeId != cands[c].typeId)
                continue;
            const double d = std::hypot(tracks_[t].last.x - cands[c].x, tracks_[t].last.y - cands[c].y);
            if (d <= cfg_.gateMm)
                pairs.push_back({d, t, c});
        }
    }
    std::sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) {
        if (a.d != b.d)
            return a.d < b.d;
        if (a.t != b.t)
            return a.t < b.t;
        return a.c < b.c;
    });
    std::vector<int> trackOfCand(cands.size(), -1);
    std::vector<char> trackMatched(tracks_.size(), 0);
    for (const Pair& p : pairs) {
        if (trackMatched[p.t] || trackOfCand[p.c] >= 0)
            continue;
        trackMatched[p.t] = 1;
        trackOfCand[p.c] = static_cast<int>(p.t);
    }

    // Update matched tracks.
    for (size_t c = 0; c < cands.size(); ++c) {
        if (trackOfCand[c] < 0)
            continue;
        Track& tr = tracks_[static_cast<size_t>(trackOfCand[c])];
        const ObjectCandidate& k = cands[c];
        const double dt = tr.prevTsUs > 0 ? static_cast<double>(ts - tr.prevTsUs) / 1e6 : 0.0;
        if (dt > 0.0 && tr.state != PMT_STATE_OCCLUDED) {
            const double ax = (k.x - tr.last.x) / dt, ay = (k.y - tr.last.y) / dt;
            tr.vx = 0.7 * tr.vx + 0.3 * ax;
            tr.vy = 0.7 * tr.vy + 0.3 * ay;
        }
        ++tr.age;
        const bool wasOccluded = tr.state == PMT_STATE_OCCLUDED;
        // Smooth the measured pose (jump when far off, e.g. returning from occlusion).
        {
            const double dm = std::hypot(k.x - tr.sx, k.y - tr.sy);
            double g = (tr.state == PMT_STATE_MOVING || tr.state == PMT_STATE_APPEARING) ? 0.6 : 0.3;
            if (dm > 10.0 || wasOccluded)
                g = 1.0;
            tr.sx += g * (k.x - tr.sx);
            tr.sy += g * (k.y - tr.sy);
            double dth = std::fmod(k.thetaDeg - tr.sth, 180.0);
            if (dth < -90.0)
                dth += 180.0;
            if (dth > 90.0)
                dth -= 180.0;
            tr.sth = std::fmod(tr.sth + g * dth + 360.0, 180.0);
        }
        tr.last = k;
        tr.last.x = tr.sx;
        tr.last.y = tr.sy;
        tr.last.thetaDeg = tr.sth;
        tr.lastSeenUs = ts;
        tr.prevTsUs = ts;
        const bool outside = std::hypot(tr.sx - tr.anchorX, tr.sy - tr.anchorY) > cfg_.anchorMm ||
                             AngleDiff180(tr.sth, tr.anchorTheta) > cfg_.anchorDeg;
        if (tr.age <= cfg_.appearFrames) {
            tr.state = PMT_STATE_APPEARING;
            tr.anchorX = tr.sx;
            tr.anchorY = tr.sy;
            tr.anchorTheta = tr.sth;
            tr.stillSinceUs = ts;
        } else if (outside) {
            tr.state = PMT_STATE_MOVING;
            tr.anchorX = tr.sx;
            tr.anchorY = tr.sy;
            tr.anchorTheta = tr.sth;
            tr.stillSinceUs = ts;
        } else {
            if (tr.state == PMT_STATE_APPEARING || tr.state == PMT_STATE_MOVING || wasOccluded) {
                tr.state = PMT_STATE_SETTLING;
                tr.stillSinceUs = ts;
            }
            if (tr.state == PMT_STATE_SETTLING &&
                static_cast<double>(ts - tr.stillSinceUs) >= cfg_.settleMs * 1000.0)
                tr.state = PMT_STATE_PLACED;
            if (tr.state == PMT_STATE_PLACED) {
                tr.vx = tr.vy = 0.0;
            }
        }
    }

    // Unmatched tracks: occluded hold or drop.
    std::vector<Track> kept;
    kept.reserve(tracks_.size() + cands.size());
    for (size_t t = 0; t < tracks_.size(); ++t) {
        Track& tr = tracks_[t];
        if (trackMatched[t]) {
            kept.push_back(std::move(tr));
            continue;
        }
        bool covered = false;
        for (const OcclusionZone& z : zones) {
            if (z.Contains({tr.last.x, tr.last.y}, cfg_.occlusionMarginMm)) {
                covered = true;
                break;
            }
        }
        const bool holding = tr.state == PMT_STATE_OCCLUDED;
        const double sinceSeenMs = static_cast<double>(ts - tr.lastSeenUs) / 1000.0;
        if ((covered || holding) && sinceSeenMs <= cfg_.occludedHoldMs) {
            tr.state = PMT_STATE_OCCLUDED;
            tr.vx = tr.vy = 0.0;
            tr.prevTsUs = ts;
            kept.push_back(std::move(tr));
        } // else: dropped (REMOVED, not emitted)
    }
    // New tracks for unmatched candidates (candidate order = blob order = deterministic).
    for (size_t c = 0; c < cands.size(); ++c) {
        if (trackOfCand[c] >= 0)
            continue;
        Track tr;
        tr.id = nextId_++;
        tr.last = cands[c];
        tr.age = 1;
        tr.state = PMT_STATE_APPEARING;
        tr.lastSeenUs = tr.prevTsUs = tr.stillSinceUs = ts;
        tr.sx = tr.anchorX = cands[c].x;
        tr.sy = tr.anchorY = cands[c].y;
        tr.sth = tr.anchorTheta = cands[c].thetaDeg;
        kept.push_back(std::move(tr));
    }
    tracks_ = std::move(kept);
    std::sort(tracks_.begin(), tracks_.end(), [](const Track& a, const Track& b) { return a.id < b.id; });

    int n = 0;
    for (const Track& tr : tracks_) {
        if (n >= capacity)
            break;
        pmt_object_t& o = out[n++];
        std::memset(&o, 0, sizeof o);
        o.trackId = tr.id;
        std::memcpy(o.typeId, tr.last.typeId.c_str(),
                    std::min(tr.last.typeId.size(), sizeof o.typeId - 1)); // rest already zeroed
        o.instanceId = tr.last.instanceId;
        o.team = tr.last.team;
        o.cls = tr.last.cls;
        o.state = tr.state;
        o.x_mm = static_cast<float>(tr.last.x);
        o.y_mm = static_cast<float>(tr.last.y);
        o.theta_deg = static_cast<float>(tr.last.thetaDeg);
        o.vx_mm_s = static_cast<float>(tr.vx);
        o.vy_mm_s = static_cast<float>(tr.vy);
        o.confidence = static_cast<float>(tr.state == PMT_STATE_OCCLUDED ? 0.5 * tr.last.confidence : tr.last.confidence);
        o.deviceTimestampUs = ts;
    }
    return n;
}

} // namespace pmt
