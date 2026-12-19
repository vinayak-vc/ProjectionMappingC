/**
 * @file TrackManager.cpp
 * @brief Fusion tracker: association, One-Euro filtering, object state machine (see TrackManager.h).
 */
#include "PMTrack/Tracking/TrackManager.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace pmt {

namespace {
// Signed angle difference a - b folded into [-period/2, period/2].
double Fold(double d, double period) {
    d = std::fmod(d, period);
    if (d < -period / 2)
        d += period;
    if (d > period / 2)
        d -= period;
    return d;
}
constexpr int64_t kSlackUs = 2000; // timing slack (frame jitter) on the settle timer
} // namespace

void TrackManager::Reset() {
    tracks_.clear();
    zones_.clear();
    nextId_ = 1;
}

bool TrackManager::Covered(const Track& t, const std::vector<OcclusionZone>& zones) const {
    for (const OcclusionZone& z : zones)
        if (z.Contains({t.x, t.y}, cfg_.occlusionMarginMm))
            return true;
    return false;
}

// Std dev of the filtered pose over the last settleMs (positions as radial rms about the mean).
bool TrackManager::WindowStable(const Track& t, int64_t ts) const {
    const int64_t from = ts - static_cast<int64_t>(cfg_.settleMs * 1000.0) - kSlackUs;
    double mx = 0, my = 0, mth = 0;
    int n = 0;
    for (const Sample& s : t.hist)
        if (s.ts >= from) {
            mx += s.x;
            my += s.y;
            mth += s.th;
            ++n;
        }
    if (n < 2)
        return false;
    mx /= n;
    my /= n;
    mth /= n;
    double vp = 0, va = 0;
    for (const Sample& s : t.hist)
        if (s.ts >= from) {
            vp += (s.x - mx) * (s.x - mx) + (s.y - my) * (s.y - my);
            va += (s.th - mth) * (s.th - mth);
        }
    return std::sqrt(vp / n) < cfg_.settleVarMm && std::sqrt(va / n) < cfg_.settleVarDeg;
}

// Restart the filters at the mean of the raw measurements of the settle window.
void TrackManager::SnapToWindowMean(Track& t, int64_t ts) {
    const int64_t from = ts - static_cast<int64_t>(cfg_.settleMs * 1000.0) - kSlackUs;
    double mx = 0, my = 0, mth = 0;
    int n = 0;
    for (const Sample& s : t.hist)
        if (s.ts >= from) {
            mx += s.rx;
            my += s.ry;
            mth += s.rth;
            ++n;
        }
    if (n < 3)
        return;
    t.x = mx / n;
    t.y = my / n;
    t.th = mth / n;
    t.fx.Rebase(t.x);
    t.fy.Rebase(t.y);
    t.fth.Rebase(t.th);
    t.vx = t.vy = 0.0;
    if (!t.hist.empty()) { // keep the history consistent with the snapped pose
        t.hist.back().x = t.x;
        t.hist.back().y = t.y;
        t.hist.back().th = t.th;
    }
}

void TrackManager::Measure(Track& t, const ObjectCandidate& c, int64_t ts) {
    const double period = Period(t.meta.cls);
    double dt = static_cast<double>(ts - t.lastTs) * 1e-6;
    if (!(dt > 0.0) || dt > 0.5)
        dt = 1.0 / 30.0;
    double thm = c.thetaDeg;
    const bool first = !t.fx.initialised();
    if (!first)
        thm = t.th + Fold(c.thetaDeg - t.th, period);
    const bool revive = t.state == PMT_STATE_OCCLUDED || t.state == PMT_STATE_LIFTED;
    if (first || revive) {
        t.fx.Reset(c.x);
        t.fy.Reset(c.y);
        t.fth.Reset(thm);
        t.x = c.x;
        t.y = c.y;
        t.th = thm;
        t.vx = t.vy = 0.0;
        t.hist.clear();
    } else if (t.state == PMT_STATE_PLACED) {
        // A resting object: median of the last 3 raw measurements (a single outlier never moves it) into a
        // slow low-pass without speed term. Leaving PLACED needs that median to move away from the pose.
        double rx[3] = {c.x, c.x, c.x}, ry[3] = {c.y, c.y, c.y}, rth[3] = {thm, thm, thm};
        const size_t m = t.hist.size();
        for (size_t k = 0; k < 2 && k < m; ++k) {
            rx[k + 1] = t.hist[m - 1 - k].rx;
            ry[k + 1] = t.hist[m - 1 - k].ry;
            rth[k + 1] = t.hist[m - 1 - k].rth;
        }
        auto med3 = [](double* v) {
            std::sort(v, v + 3);
            return v[1];
        };
        const double mx = med3(rx), my = med3(ry), mth = med3(rth);
        if (std::hypot(mx - t.x, my - t.y) > cfg_.moveMm || std::fabs(mth - t.th) > cfg_.placedExitDeg) {
            t.fx.Reset(mx);
            t.fy.Reset(my);
            t.fth.Reset(mth);
            t.x = mx;
            t.y = my;
            t.th = mth;
            t.state = PMT_STATE_MOVING;
            t.stillSinceTs = ts;
            t.wasPlaced = false;
        } else {
            OneEuroParams pp = cfg_.posFilter, ap = cfg_.angFilter;
            pp.minCutoffHz *= cfg_.placedCutoffScale;
            ap.minCutoffHz *= cfg_.placedCutoffScale;
            pp.beta = ap.beta = 0.0;
            t.fx.SetParams(pp);
            t.fy.SetParams(pp);
            t.fth.SetParams(ap);
            t.x = t.fx.Filter(mx, dt);
            t.y = t.fy.Filter(my, dt);
            t.th = t.fth.Filter(mth, dt);
        }
        t.vx = t.vy = 0.0;
        t.fx.SetParams(cfg_.posFilter);
        t.fy.SetParams(cfg_.posFilter);
        t.fth.SetParams(cfg_.angFilter);
    } else {
        t.x = t.fx.Filter(c.x, dt);
        t.y = t.fy.Filter(c.y, dt);
        t.th = t.fth.Filter(thm, dt);
        t.vx = t.fx.derivative();
        t.vy = t.fy.derivative();
    }
    const ObjectCandidate prev = t.meta;
    t.meta = c;
    t.meta.typeId = prev.typeId;
    t.age += 1;
    t.miss = t.uncovered = 0;
    t.lastSeenTs = t.lastTs = ts;
    t.hist.push_back({ts, t.x, t.y, t.th, c.x, c.y, thm});
    const int64_t keep = static_cast<int64_t>(std::max(cfg_.settleMs, cfg_.moveWindowMs) * 1000.0) + 150000;
    size_t drop = 0;
    while (drop < t.hist.size() && t.hist[drop].ts < ts - keep)
        ++drop;
    if (drop > 0)
        t.hist.erase(t.hist.begin(), t.hist.begin() + static_cast<std::ptrdiff_t>(drop));

    if (revive) {
        const bool near = std::hypot(t.x - t.ax, t.y - t.ay) <= cfg_.moveMm && std::fabs(t.th - t.ath) <= cfg_.moveDeg;
        if (t.wasPlaced && near) {
            t.state = PMT_STATE_PLACED;
        } else {
            t.state = PMT_STATE_SETTLING;
            t.stillSinceTs = ts;
        }
        return;
    }
    Classify(t, ts);
}

// The candidate outline is in the candidate's local frame (its raw theta). Re-express it in the frame of the pose this
// track reports (filtered theta, wrapped to the class period), so that frame + outline reproduce the measured shape.
void TrackManager::TakeOutline(Track& t, const ObjectCandidate& c, int64_t ts) {
    if (c.outline.size() < 3)
        return; // keep the last known outline
    if (t.state == PMT_STATE_PLACED && !t.outline.empty() &&
        ts - t.outlineTs < static_cast<int64_t>(cfg_.outlineRefreshMs * 1000.0))
        return;
    const double period = Period(t.meta.cls);
    double rep = std::fmod(t.th, period);
    if (rep < 0.0)
        rep += period;
    const double d = (c.thetaDeg - rep) * 3.14159265358979323846 / 180.0, cs = std::cos(d), sn = std::sin(d);
    std::vector<Vec2> pts;
    pts.reserve(c.outline.size());
    for (const Vec2& p : c.outline)
        pts.push_back({cs * p.x - sn * p.y, sn * p.x + cs * p.y});
    t.outlineTs = ts;
    bool changed = pts.size() != t.outline.size();
    for (size_t i = 0; !changed && i < pts.size(); ++i)
        changed = std::hypot(pts[i].x - t.outline[i].x, pts[i].y - t.outline[i].y) > cfg_.outlineChangeMm;
    if (!changed)
        return;
    t.outline = std::move(pts);
    if (++outlineSerial_ == 0)
        ++outlineSerial_;
    t.outlineVersion = outlineSerial_;
}

const std::vector<Vec2>* TrackManager::Outline(int trackId, uint32_t* version) const noexcept {
    for (const Track& t : tracks_)
        if (t.id == trackId && !t.dead && !t.outline.empty()) {
            if (version != nullptr)
                *version = t.outlineVersion;
            return &t.outline;
        }
    return nullptr;
}

void TrackManager::Classify(Track& t, int64_t ts) {
    // Pose change within the move window (filtered pose; robust against per-sample noise).
    const int64_t from = ts - static_cast<int64_t>(cfg_.moveWindowMs * 1000.0) - kSlackUs;
    const Sample* old = nullptr;
    for (const Sample& s : t.hist)
        if (s.ts >= from) {
            old = &s;
            break;
        }
    double dpos = 0, dang = 0;
    if (old != nullptr) {
        dpos = std::hypot(t.x - old->x, t.y - old->y);
        dang = std::fabs(t.th - old->th);
    }
    const bool moved = dpos > cfg_.moveMm || dang > cfg_.moveDeg;
    const bool still = dpos < cfg_.stillMm && dang < cfg_.stillDeg;
    switch (t.state) {
    case PMT_STATE_APPEARING:
        if (t.age >= cfg_.appearFrames) {
            if (moved) {
                t.state = PMT_STATE_MOVING;
                t.stillSinceTs = ts;
            } else {
                t.state = PMT_STATE_SETTLING;
            }
        }
        break;
    case PMT_STATE_MOVING:
        if (still) {
            t.state = PMT_STATE_SETTLING;
            t.stillSinceTs = ts;
            t.ax = t.x;
            t.ay = t.y;
            t.ath = t.th;
        } else {
            t.stillSinceTs = ts;
        }
        break;
    case PMT_STATE_SETTLING:
        if (moved) {
            t.state = PMT_STATE_MOVING;
            t.stillSinceTs = ts;
        } else if (!still) {
            t.stillSinceTs = ts; // creeping: restart the timer
        } else if (ts - t.stillSinceTs + kSlackUs >= static_cast<int64_t>(cfg_.settleMs * 1000.0) &&
                   !t.hist.empty() && ts - t.hist.front().ts + kSlackUs >= static_cast<int64_t>(cfg_.settleMs * 1000.0)) {
            if (WindowStable(t, ts)) {
                SnapToWindowMean(t, ts);
                t.state = PMT_STATE_PLACED;
                t.ax = t.x;
                t.ay = t.y;
                t.ath = t.th;
            } else {
                t.stillSinceTs = ts;
            }
        }
        break;
    case PMT_STATE_PLACED:
        break; // leaving PLACED is decided in Measure() (median of raw measurements)
    default:
        break;
    }
}

void TrackManager::Miss(Track& t, const std::vector<OcclusionZone>& zones, int64_t ts) {
    ++t.miss;
    if (t.state == PMT_STATE_APPEARING) {
        t.dead = true; // never confirmed: drop silently
        return;
    }
    const bool covered = Covered(t, zones);
    t.uncovered = covered ? 0 : t.uncovered + 1;
    switch (t.state) {
    case PMT_STATE_MOVING:
    case PMT_STATE_SETTLING:
    case PMT_STATE_PLACED:
        if (covered) {
            t.wasPlaced = t.state == PMT_STATE_PLACED;
            t.state = PMT_STATE_OCCLUDED;
            t.lostSinceTs = ts;
            t.vx = t.vy = 0.0;
        } else if (t.uncovered >= cfg_.missToleranceFrames) {
            t.wasPlaced = t.state == PMT_STATE_PLACED;
            t.state = PMT_STATE_LIFTED;
            t.lostSinceTs = ts;
            t.vx = t.vy = 0.0;
        }
        break;
    case PMT_STATE_OCCLUDED:
        if (!covered && t.uncovered >= cfg_.missToleranceFrames) { // the arm left without the object
            t.state = PMT_STATE_LIFTED;
            t.lostSinceTs = ts;
        }
        break;
    default:
        break;
    }
}

int TrackManager::Update(const std::vector<ObjectCandidate>& depthCands, bool haveDepth,
                         const std::vector<ObjectCandidate>& cardCands, bool haveCards,
                         const std::vector<OcclusionZone>& zones, int64_t ts, pmt_object_t* out, int capacity) {
    if (haveDepth)
        zones_ = zones;
    tracks_.erase(std::remove_if(tracks_.begin(), tracks_.end(),
                                 [](const Track& t) { return t.dead || t.removedReported; }),
                  tracks_.end());

    struct Cand {
        const ObjectCandidate* c;
        bool card;
    };
    std::vector<Cand> cands;
    for (const ObjectCandidate& c : depthCands)
        cands.push_back({&c, false});
    for (const ObjectCandidate& c : cardCands)
        cands.push_back({&c, true});

    // Greedy association by distance to the predicted pose.
    struct Pair {
        double d;
        size_t t, c;
    };
    std::vector<Pair> pairs;
    for (size_t ti = 0; ti < tracks_.size(); ++ti) {
        const Track& t = tracks_[ti];
        const bool moving = t.state == PMT_STATE_MOVING || t.state == PMT_STATE_SETTLING || t.state == PMT_STATE_APPEARING;
        const double dt = std::clamp(static_cast<double>(ts - t.lastTs) * 1e-6, 0.0, 0.2);
        const double px = t.x + (moving ? t.vx * dt : 0.0), py = t.y + (moving ? t.vy * dt : 0.0);
        const double period = Period(t.meta.cls);
        if (t.state == PMT_STATE_REMOVED)
            continue;
        for (size_t ci = 0; ci < cands.size(); ++ci) {
            const ObjectCandidate& c = *cands[ci].c;
            if (cands[ci].card != t.fromCards || c.cls != t.meta.cls || c.typeId != t.meta.typeId)
                continue;
            if (t.fromCards && c.instanceId != t.meta.instanceId)
                continue;
            const double d = std::hypot(c.x - px, c.y - py);
            if (d > cfg_.gateMm || std::fabs(Fold(c.thetaDeg - t.th, period)) > cfg_.gateDeg)
                continue;
            pairs.push_back({d, ti, ci});
        }
    }
    std::sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) {
        if (a.d != b.d)
            return a.d < b.d;
        return a.t != b.t ? a.t < b.t : a.c < b.c;
    });
    std::vector<int> trackOf(cands.size(), -1);
    std::vector<char> matched(tracks_.size(), 0);
    for (const Pair& p : pairs) {
        if (matched[p.t] || trackOf[p.c] >= 0)
            continue;
        matched[p.t] = 1;
        trackOf[p.c] = static_cast<int>(p.t);
    }
    for (size_t ci = 0; ci < cands.size(); ++ci)
        if (trackOf[ci] >= 0)
            {
                Track& mt = tracks_[static_cast<size_t>(trackOf[ci])];
                Measure(mt, *cands[ci].c, ts);
                TakeOutline(mt, *cands[ci].c, ts);
            }
    for (size_t ti = 0; ti < tracks_.size(); ++ti) {
        Track& t = tracks_[ti];
        if (matched[ti])
            continue;
        if (t.fromCards ? haveCards : haveDepth)
            Miss(t, zones_, ts);
        // Timers (also in frames where the track's own channel did not run).
        if (t.state == PMT_STATE_OCCLUDED && ts - t.lostSinceTs > static_cast<int64_t>(cfg_.occludedGraceMs * 1000.0)) {
            t.state = PMT_STATE_LIFTED;
            t.lostSinceTs = ts;
        } else if (t.state == PMT_STATE_LIFTED && ts - t.lostSinceTs >= static_cast<int64_t>(cfg_.liftedHoldMs * 1000.0)) {
            t.state = PMT_STATE_REMOVED;
        }
        t.lastTs = ts;
    }
    for (size_t ci = 0; ci < cands.size(); ++ci) {
        if (trackOf[ci] >= 0)
            continue;
        const ObjectCandidate& c = *cands[ci].c;
        Track t;
        t.id = nextId_++;
        t.fromCards = cands[ci].card;
        t.meta = c;
        t.fx.SetParams(cfg_.posFilter);
        t.fy.SetParams(cfg_.posFilter);
        t.fth.SetParams(cfg_.angFilter);
        t.state = PMT_STATE_APPEARING;
        t.stillSinceTs = ts;
        Measure(t, c, ts);
        TakeOutline(t, c, ts);
        t.ax = t.x;
        t.ay = t.y;
        t.ath = t.th;
        tracks_.push_back(std::move(t));
    }
    std::sort(tracks_.begin(), tracks_.end(), [](const Track& a, const Track& b) { return a.id < b.id; });

    int n = 0;
    for (Track& t : tracks_) {
        if (t.dead)
            continue;
        if (n >= capacity)
            break;
        pmt_object_t& o = out[n++];
        std::memset(&o, 0, sizeof o);
        o.trackId = t.id;
        std::memcpy(o.typeId, t.meta.typeId.c_str(), std::min(t.meta.typeId.size(), sizeof o.typeId - 1));
        o.instanceId = t.meta.instanceId;
        o.team = t.meta.team;
        o.cls = t.meta.cls;
        o.state = t.state;
        double th = std::fmod(t.th, Period(t.meta.cls));
        if (th < 0.0)
            th += Period(t.meta.cls);
        o.x_mm = static_cast<float>(t.x);
        o.y_mm = static_cast<float>(t.y);
        o.theta_deg = static_cast<float>(th);
        const bool still = t.state == PMT_STATE_PLACED || t.state == PMT_STATE_OCCLUDED || t.state == PMT_STATE_LIFTED ||
                           t.state == PMT_STATE_REMOVED;
        o.vx_mm_s = still ? 0.0f : static_cast<float>(t.vx);
        o.vy_mm_s = still ? 0.0f : static_cast<float>(t.vy);
        double conf = t.meta.confidence;
        if (t.state == PMT_STATE_OCCLUDED)
            conf *= 0.5;
        else if (t.state == PMT_STATE_LIFTED)
            conf *= 0.25;
        else if (t.state == PMT_STATE_REMOVED)
            conf = 0.0;
        o.confidence = static_cast<float>(conf);
        o.deviceTimestampUs = ts;
        if (t.state == PMT_STATE_REMOVED)
            t.removedReported = true;
    }
    return n;
}

} // namespace pmt
