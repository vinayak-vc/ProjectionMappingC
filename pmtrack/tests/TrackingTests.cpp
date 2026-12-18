// Fusion and tracking (M2-09): One-Euro filter, association, state machine transitions (unit tests on
// fabricated candidates), then scenario tests through the whole perception path on the synthetic harness.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <map>
#include <random>

#include <thread>

#include "PMTrack/C_API/TrackerAPI.h"
#include "PMTrack/Perception/CardChannel.h"
#include "PMTrack/Perception/DepthPerception.h"
#include "PMTrack/Pipeline/TrackerCore.h"
#include "PMTrack/Tracking/OneEuro.h"
#include "PMTrack/Tracking/TrackManager.h"
#include "synthetic/Scenario.h"

namespace {

using pmt_test::Scenario;
using pmt_test::World;

constexpr int64_t kDt = 33333; // 30 fps

double AngDiff(double a, double b, double period = 360.0) {
    double d = std::fmod(a - b, period);
    if (d < -period / 2)
        d += period;
    if (d > period / 2)
        d -= period;
    return std::fabs(d);
}

pmt::ObjectCandidate Card(int instance, double x, double y, double th, const char* type = "card.fuel") {
    pmt::ObjectCandidate c;
    c.cls = PMT_CLASS_CARD;
    c.typeId = type;
    c.instanceId = instance;
    c.team = -1;
    c.x = x;
    c.y = y;
    c.thetaDeg = th;
    c.confidence = 1.0;
    return c;
}

pmt::ObjectCandidate Book(double x, double y, double th) {
    pmt::ObjectCandidate c;
    c.cls = PMT_CLASS_BOOK;
    c.typeId = "book.generic";
    c.x = x;
    c.y = y;
    c.thetaDeg = th;
    c.confidence = 0.9;
    return c;
}

pmt::OcclusionZone Zone(double x0, double y0, double x1, double y1) {
    pmt::OcclusionZone z;
    z.hull = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    z.bboxMin = {x0, y0};
    z.bboxMax = {x1, y1};
    z.centroid = {(x0 + x1) / 2, (y0 + y1) / 2};
    return z;
}

// Frame-by-frame driver for the unit tests.
struct Sim {
    pmt::TrackManager tm;
    int64_t ts = 0;
    int frame = 0;
    std::vector<pmt_object_t> out = std::vector<pmt_object_t>(64);
    int n = 0;
    explicit Sim(pmt::TrackerConfig cfg = {}) : tm(cfg) {}

    void Step(const std::vector<pmt::ObjectCandidate>& cards, const std::vector<pmt::ObjectCandidate>& depth = {},
              const std::vector<pmt::OcclusionZone>& zones = {}, bool haveDepth = true, bool haveCards = true) {
        ts = static_cast<int64_t>(frame++) * kDt;
        n = tm.Update(depth, haveDepth, cards, haveCards, zones, ts, out.data(), 64);
    }
    void Repeat(int frames, const std::vector<pmt::ObjectCandidate>& cards, const std::vector<pmt::ObjectCandidate>& depth = {},
                const std::vector<pmt::OcclusionZone>& zones = {}) {
        for (int i = 0; i < frames; ++i)
            Step(cards, depth, zones);
    }
    const pmt_object_t* Find(int id) const {
        for (int i = 0; i < n; ++i)
            if (out[static_cast<size_t>(i)].trackId == id)
                return &out[static_cast<size_t>(i)];
        return nullptr;
    }
    pmt_state_t State(int id = 1) const {
        const pmt_object_t* o = Find(id);
        return o ? o->state : static_cast<pmt_state_t>(-1);
    }
    double Ms() const { return static_cast<double>(ts) / 1000.0; }
};

} // namespace

// ------------------------------------------------------------------------------------------ One-Euro

TEST(PMTrackOneEuro, FirstSampleInitialisesAndConstantSignalIsExact) {
    pmt::OneEuro f;
    EXPECT_FALSE(f.initialised());
    EXPECT_DOUBLE_EQ(f.Filter(5.0, 0.033), 5.0);
    for (int i = 0; i < 50; ++i)
        EXPECT_NEAR(f.Filter(5.0, 0.033), 5.0, 1e-12);
    EXPECT_NEAR(f.derivative(), 0.0, 1e-9);
}

TEST(PMTrackOneEuro, SmoothsJitterWhenStillAndFollowsWhenMoving) {
    std::mt19937 rng(7);
    std::normal_distribution<double> nd(0.0, 0.5);
    pmt::OneEuro f(pmt::TrackerConfig{}.posFilter);
    double sumRaw = 0, sumF = 0;
    int n = 0;
    for (int i = 0; i < 300; ++i) {
        const double raw = 100.0 + nd(rng);
        const double y = f.Filter(raw, 1.0 / 30);
        if (i >= 60) {
            sumRaw += (raw - 100.0) * (raw - 100.0);
            sumF += (y - 100.0) * (y - 100.0);
            ++n;
        }
    }
    EXPECT_LT(std::sqrt(sumF / n), 0.35 * std::sqrt(sumRaw / n)); // about 3x quieter at 1 Hz (settled jitter)
    // Ramp 300 mm/s: after the transient the lag is below one frame.
    pmt::OneEuro g(pmt::TrackerConfig{}.posFilter);
    double x = 0, y = 0, lag = 0;
    for (int i = 0; i < 90; ++i) {
        x = 300.0 * i / 30.0;
        y = g.Filter(x, 1.0 / 30);
        if (i == 60)
            lag = x - y;
    }
    EXPECT_LT(lag, 10.0); // one frame at 300 mm/s = 10 mm
    EXPECT_NEAR(g.derivative(), 300.0, 15.0);
    // Reset(x) restarts clean.
    g.Reset(7.0);
    EXPECT_DOUBLE_EQ(g.value(), 7.0);
    EXPECT_DOUBLE_EQ(g.derivative(), 0.0);
}

// ------------------------------------------------------------------------------ state machine, transitions

TEST(PMTrackStates, AppearingThenSettlingThenPlacedAfterSettleTime) {
    Sim s;
    s.Step({Card(1, 100, 50, 30)});
    EXPECT_EQ(s.State(), PMT_STATE_APPEARING);
    s.Step({Card(1, 100, 50, 30)});
    EXPECT_EQ(s.State(), PMT_STATE_APPEARING);
    s.Step({Card(1, 100, 50, 30)});
    EXPECT_EQ(s.State(), PMT_STATE_SETTLING); // appearFrames = 3
    double placedAt = -1;
    for (int i = 0; i < 20; ++i) {
        s.Step({Card(1, 100, 50, 30)});
        if (s.State() == PMT_STATE_PLACED && placedAt < 0)
            placedAt = s.Ms();
    }
    EXPECT_GE(placedAt, 299.0); // not before 300 ms of stillness (from the first sighting)
    EXPECT_LE(placedAt, 300.0 + 34.0);
    const pmt_object_t* o = s.Find(1);
    ASSERT_NE(o, nullptr);
    EXPECT_STREQ(o->typeId, "card.fuel");
    EXPECT_EQ(o->instanceId, 1);
    EXPECT_EQ(o->cls, PMT_CLASS_CARD);
    EXPECT_NEAR(o->x_mm, 100.0, 1e-3);
    EXPECT_NEAR(o->theta_deg, 30.0, 1e-3);
    EXPECT_FLOAT_EQ(o->vx_mm_s, 0.0f);
}

TEST(PMTrackStates, AppearingStraightIntoMovingWhenSlidingFast) {
    Sim s;
    for (int i = 0; i < 4; ++i)
        s.Step({Card(1, 100 + 6.0 * i, 0, 0)}); // 180 mm/s from the first frame
    EXPECT_EQ(s.State(), PMT_STATE_MOVING);
}

TEST(PMTrackStates, PlacedToMovingToSettlingToPlaced) {
    Sim s;
    s.Repeat(20, {Card(1, 100, 0, 0)});
    ASSERT_EQ(s.State(), PMT_STATE_PLACED);
    bool sawMoving = false;
    for (int i = 1; i <= 15; ++i) { // slide 5 mm per frame
        s.Step({Card(1, 100 + 5.0 * i, 0, 0)});
        sawMoving = sawMoving || s.State() == PMT_STATE_MOVING;
    }
    EXPECT_TRUE(sawMoving);
    EXPECT_EQ(s.State(), PMT_STATE_MOVING);
    EXPECT_GT(s.Find(1)->vx_mm_s, 100.0f);
    bool sawSettling = false;
    int placedAfter = -1;
    for (int i = 0; i < 40; ++i) {
        s.Step({Card(1, 175, 0, 0)});
        sawSettling = sawSettling || s.State() == PMT_STATE_SETTLING;
        if (s.State() == PMT_STATE_PLACED && placedAfter < 0)
            placedAfter = i;
    }
    EXPECT_TRUE(sawSettling);
    EXPECT_GT(placedAfter, 0);
    EXPECT_EQ(s.State(), PMT_STATE_PLACED);
    EXPECT_NEAR(s.Find(1)->x_mm, 175.0, 0.5);
    EXPECT_EQ(s.Find(1)->trackId, 1); // one track all along
    EXPECT_EQ(s.n, 1);
}

TEST(PMTrackStates, SettlingBackToMovingBeforePlaced) {
    Sim s;
    s.Repeat(5, {Card(1, 0, 0, 0)});
    ASSERT_EQ(s.State(), PMT_STATE_SETTLING);
    for (int i = 1; i <= 6; ++i)
        s.Step({Card(1, 6.0 * i, 0, 0)});
    EXPECT_EQ(s.State(), PMT_STATE_MOVING);
}

TEST(PMTrackStates, PlacedTolerantToJitterAndSlowFilteredNudgeStaysPlaced) {
    Sim s;
    std::mt19937 rng(3);
    std::normal_distribution<double> nd(0.0, 0.4);
    for (int i = 0; i < 90; ++i)
        s.Step({Card(1, 100 + nd(rng), 50 + nd(rng), 10 + 0.1 * nd(rng))});
    EXPECT_EQ(s.State(), PMT_STATE_PLACED); // sensor noise alone never knocks it out of PLACED
}

TEST(PMTrackStates, PlacedToOccludedHoldsPoseAndReturnsAsPlacedWithTheSameId) {
    Sim s;
    const auto arm = std::vector<pmt::OcclusionZone>{Zone(50, -100, 150, 100)};
    s.Repeat(20, {Card(1, 100, 0, 45)});
    ASSERT_EQ(s.State(), PMT_STATE_PLACED);
    s.Step({}, {}, arm); // card vanishes under the arm
    EXPECT_EQ(s.State(), PMT_STATE_OCCLUDED);
    const pmt_object_t held = *s.Find(1);
    EXPECT_FLOAT_EQ(held.confidence, 0.5f); // half confidence while held
    for (int i = 0; i < 30; ++i) { // 1 s < 1.5 s grace
        s.Step({}, {}, arm);
        ASSERT_EQ(s.State(), PMT_STATE_OCCLUDED) << i;
        EXPECT_FLOAT_EQ(s.Find(1)->x_mm, held.x_mm); // held pose does not drift
        EXPECT_FLOAT_EQ(s.Find(1)->theta_deg, held.theta_deg);
    }
    s.Step({Card(1, 100.2, 0.1, 45.1)}, {}, {});
    EXPECT_EQ(s.State(), PMT_STATE_PLACED); // came back where it was: straight to PLACED
    EXPECT_EQ(s.Find(1)->trackId, 1);
    EXPECT_EQ(s.n, 1);
}

TEST(PMTrackStates, OccludedReturnsSettlingWhenMovedUnderTheArm) {
    Sim s;
    const auto arm = std::vector<pmt::OcclusionZone>{Zone(50, -100, 250, 100)};
    s.Repeat(20, {Card(1, 100, 0, 0)});
    s.Repeat(5, {}, {}, arm);
    ASSERT_EQ(s.State(), PMT_STATE_OCCLUDED);
    s.Step({Card(1, 140, 10, 20)}, {}, {}); // 41 mm away, 20 deg: inside the gates, moved
    EXPECT_EQ(s.State(), PMT_STATE_SETTLING);
    EXPECT_EQ(s.Find(1)->trackId, 1);
    EXPECT_NEAR(s.Find(1)->x_mm, 140.0, 1e-3); // filter restarted at the measurement
    s.Repeat(15, {Card(1, 140, 10, 20)});
    EXPECT_EQ(s.State(), PMT_STATE_PLACED);
}

TEST(PMTrackStates, OccludedGraceExpiresToLiftedThenRemovedReportedOnce) {
    Sim s;
    const auto arm = std::vector<pmt::OcclusionZone>{Zone(50, -100, 150, 100)};
    s.Repeat(20, {Card(1, 100, 0, 0)});
    s.Repeat(3, {}, {}, arm);
    ASSERT_EQ(s.State(), PMT_STATE_OCCLUDED);
    const double t0 = s.Ms();
    double liftedAt = -1, removedAt = -1;
    int removedReports = 0;
    for (int i = 0; i < 120; ++i) {
        s.Step({}, {}, arm); // the arm never leaves
        if (s.State() == PMT_STATE_LIFTED && liftedAt < 0)
            liftedAt = s.Ms();
        if (s.State() == PMT_STATE_REMOVED) {
            ++removedReports;
            if (removedAt < 0)
                removedAt = s.Ms();
        }
    }
    EXPECT_NEAR(liftedAt - t0, 1500.0, 70.0); // grace 1.5 s
    EXPECT_NEAR(removedAt - liftedAt, 300.0, 70.0);
    EXPECT_EQ(removedReports, 1);
    EXPECT_EQ(s.n, 0); // gone from the snapshot afterwards
}

TEST(PMTrackStates, ShortDropoutsAreToleratedThenLiftedThenRemoved) {
    Sim s;
    s.Repeat(20, {Card(1, 100, 0, 0)});
    ASSERT_EQ(s.State(), PMT_STATE_PLACED);
    s.Step({});
    s.Step({});
    EXPECT_EQ(s.State(), PMT_STATE_PLACED); // 2 missed frames, nobody covers it: still placed
    s.Step({Card(1, 100, 0, 0)});
    EXPECT_EQ(s.State(), PMT_STATE_PLACED);
    for (int i = 0; i < 3; ++i)
        s.Step({});
    EXPECT_EQ(s.State(), PMT_STATE_LIFTED); // third consecutive miss
    EXPECT_FLOAT_EQ(s.Find(1)->vx_mm_s, 0.0f);
    EXPECT_LT(s.Find(1)->confidence, 0.5f);
    int steps = 0;
    while (s.State() != PMT_STATE_REMOVED && steps++ < 30)
        s.Step({});
    EXPECT_EQ(s.State(), PMT_STATE_REMOVED);
    EXPECT_NEAR(steps * 33.3, 300.0, 70.0);
    s.Step({});
    EXPECT_EQ(s.n, 0);
}

TEST(PMTrackStates, LiftedReturnsAsSamePlacedTrackWhenSeenAgainInPlace) {
    Sim s;
    s.Repeat(20, {Card(1, 100, 0, 0)});
    s.Repeat(5, {});
    ASSERT_EQ(s.State(), PMT_STATE_LIFTED);
    s.Step({Card(1, 100.3, 0, 0)});
    EXPECT_EQ(s.State(), PMT_STATE_PLACED);
    EXPECT_EQ(s.Find(1)->trackId, 1);
}

TEST(PMTrackStates, ArmLeavesWithoutTheObjectOccludedToLifted) {
    Sim s;
    const auto arm = std::vector<pmt::OcclusionZone>{Zone(50, -100, 150, 100)};
    s.Repeat(20, {Card(1, 100, 0, 0)});
    s.Repeat(5, {}, {}, arm);
    ASSERT_EQ(s.State(), PMT_STATE_OCCLUDED);
    s.Step({}, {}, {});
    s.Step({}, {}, {});
    EXPECT_EQ(s.State(), PMT_STATE_OCCLUDED); // tolerance
    s.Step({}, {}, {});
    EXPECT_EQ(s.State(), PMT_STATE_LIFTED);   // the zone is gone and so is the card: it left with the arm
}

TEST(PMTrackStates, MovingToOccludedWhenCoveredWhileSliding) {
    Sim s;
    const auto arm = std::vector<pmt::OcclusionZone>{Zone(150, -100, 450, 100)};
    for (int i = 0; i < 12; ++i)
        s.Step({Card(1, 100 + 8.0 * i, 0, 0)});
    ASSERT_EQ(s.State(), PMT_STATE_MOVING);
    s.Step({}, {}, arm);
    EXPECT_EQ(s.State(), PMT_STATE_OCCLUDED);
    EXPECT_FLOAT_EQ(s.Find(1)->vx_mm_s, 0.0f);
}

TEST(PMTrackStates, UnconfirmedTrackThatVanishesIsDroppedSilently) {
    Sim s;
    s.Step({Card(1, 100, 0, 0)});
    EXPECT_EQ(s.State(), PMT_STATE_APPEARING);
    s.Step({}); // never confirmed: no LIFTED/REMOVED noise
    EXPECT_EQ(s.n, 0);
    s.Step({});
    EXPECT_EQ(s.n, 0);
}

// ------------------------------------------------------------------------------------ association

TEST(PMTrackAssociation, GatesAreSixtyMillimetresAndThirtyDegrees) {
    {
        Sim s; // 50 mm jump: same track; 70 mm: new track (the old one is lost)
        s.Repeat(10, {Card(1, 0, 0, 0)});
        s.Step({Card(1, 50, 0, 0)});
        EXPECT_EQ(s.n, 1);
        EXPECT_EQ(s.out[0].trackId, 1);
    }
    {
        Sim s;
        s.Repeat(10, {Card(1, 0, 0, 0)});
        s.Step({Card(1, 70, 0, 0)});
        ASSERT_EQ(s.n, 2);
        EXPECT_EQ(s.out[1].trackId, 2); // new id
        EXPECT_EQ(s.out[1].state, PMT_STATE_APPEARING);
    }
    {
        Sim s; // 25 deg turn: same track; 40 deg: new
        s.Repeat(10, {Card(1, 0, 0, 0)});
        s.Step({Card(1, 0, 0, 25)});
        EXPECT_EQ(s.n, 1);
    }
    {
        Sim s;
        s.Repeat(10, {Card(1, 0, 0, 0)});
        s.Step({Card(1, 0, 0, 40)});
        EXPECT_EQ(s.n, 2);
    }
}

TEST(PMTrackAssociation, TypeAndInstanceMustMatchAndNearestWins) {
    Sim s;
    // Two fuel cards (instances 1 and 2) 30 mm apart plus an ammo card in between: never mixed up.
    for (int i = 0; i < 10; ++i)
        s.Step({Card(1, 0, 0, 0), Card(2, 30, 0, 0), Card(0, 15, 0, 0, "card.ammo")});
    ASSERT_EQ(s.n, 3);
    std::map<std::string, int> idOf;
    for (int i = 0; i < 3; ++i)
        idOf[std::string(s.out[static_cast<size_t>(i)].typeId) + "/" + std::to_string(s.out[static_cast<size_t>(i)].instanceId)] =
            s.out[static_cast<size_t>(i)].trackId;
    s.Step({Card(0, 16, 0, 0, "card.ammo"), Card(2, 31, 0, 0), Card(1, 1, 0, 0)}); // different order
    ASSERT_EQ(s.n, 3);
    for (int i = 0; i < 3; ++i)
        EXPECT_EQ(idOf[std::string(s.out[static_cast<size_t>(i)].typeId) + "/" + std::to_string(s.out[static_cast<size_t>(i)].instanceId)],
                  s.out[static_cast<size_t>(i)].trackId);
}

TEST(PMTrackAssociation, TwoBooksKeepTheirIdsAndBooksFoldAngleModulo180) {
    Sim s;
    for (int i = 0; i < 15; ++i)
        s.Step({}, {Book(-200, 0, 178.0), Book(200, 0, 90.0)});
    ASSERT_EQ(s.n, 2);
    const int idA = s.out[0].trackId, idB = s.out[1].trackId;
    // Book A's angle noise wraps over 180: 178 -> 1 is a 3 deg change, same track, theta stays continuous.
    s.Step({}, {Book(-199, 1, 1.0), Book(201, 0, 90.0)});
    ASSERT_EQ(s.n, 2);
    EXPECT_EQ(s.out[0].trackId, idA);
    EXPECT_EQ(s.out[1].trackId, idB);
    EXPECT_LT(s.out[0].theta_deg, 180.0f);
    EXPECT_LE(AngDiff(s.out[0].theta_deg, 178.0, 180.0), 3.0);
    EXPECT_EQ(s.out[0].cls, PMT_CLASS_BOOK);
}

TEST(PMTrackAssociation, CardAngleWrapsThrough360Continuously) {
    Sim s;
    double worst = 0;
    for (int i = 0; i < 40; ++i) {
        const double th = std::fmod(340.0 + 1.5 * i, 360.0); // crosses 360 at i = 14
        s.Step({Card(1, 0, 0, th)});
        worst = std::max(worst, AngDiff(s.Find(1)->theta_deg, th));
        EXPECT_GE(s.Find(1)->theta_deg, 0.0f);
        EXPECT_LT(s.Find(1)->theta_deg, 360.0f);
    }
    EXPECT_LT(worst, 5.0);
    EXPECT_EQ(s.n, 1);
}

TEST(PMTrackAssociation, ChannelsAreJudgedIndependentlyAndIdsAreNeverReused) {
    Sim s;
    // Within a frame the depth candidates are numbered first: book = track 1, card = track 2.
    s.Repeat(20, {Card(1, 0, 0, 0)}, {Book(300, 0, 0)});
    ASSERT_EQ(s.n, 2);
    ASSERT_EQ(s.State(1), PMT_STATE_PLACED);
    ASSERT_EQ(s.State(2), PMT_STATE_PLACED);
    // Depth-only frames (no IR): the card track must not be considered missing.
    for (int i = 0; i < 10; ++i)
        s.Step({}, {Book(300, 0, 0)}, {}, true, false);
    EXPECT_EQ(s.State(1), PMT_STATE_PLACED);
    EXPECT_EQ(s.State(2), PMT_STATE_PLACED);
    // IR-only frames: the book is not missing either.
    for (int i = 0; i < 10; ++i)
        s.Step({Card(1, 0, 0, 0)}, {}, {}, false, true);
    EXPECT_EQ(s.State(1), PMT_STATE_PLACED);
    // Remove the card for good, then bring a new one: new id (3), never 2.
    for (int i = 0; i < 25; ++i)
        s.Step({}, {Book(300, 0, 0)});
    EXPECT_EQ(s.Find(2), nullptr);
    s.Step({Card(1, 0, 0, 0)}, {Book(300, 0, 0)});
    EXPECT_NE(s.Find(3), nullptr);
}

TEST(PMTrackAssociation, CapacityIsRespectedAndResetStartsOver) {
    Sim s;
    std::vector<pmt::ObjectCandidate> many;
    for (int i = 0; i < 10; ++i)
        many.push_back(Card(i, 100.0 * i, 0, 0));
    pmt_object_t small[4];
    const int n = s.tm.Update({}, true, many, true, {}, 0, small, 4);
    EXPECT_EQ(n, 4);
    s.tm.Reset();
    EXPECT_EQ(s.tm.trackCount(), 0u);
    const int m = s.tm.Update({}, true, {Card(1, 0, 0, 0)}, true, {}, 0, small, 4);
    EXPECT_EQ(m, 1);
    EXPECT_EQ(small[0].trackId, 1); // ids restart after Reset
}

// ================================================================================ scenario tests
// Synthetic depth + IR frames (tests/synthetic) through DepthPerception, CardChannel and TrackManager,
// the same chain TrackerCore runs, synchronously.

namespace {

struct Frame1 {
    int idx = 0;
    double tMs = 0;
    std::vector<pmt_object_t> objs;
    std::vector<pmt::ObjectCandidate> depthCands, cardCands;
    std::vector<pmt_test::TruthObject> truth;
};

struct RunResult {
    std::vector<Frame1> frames;
    double cardMsMax = 0, depthMsMax = 0, fusionMsMax = 0;
};

RunResult RunScenario(Scenario& s, int frames) {
    World& w = World::Get();
    std::unique_ptr<pmt::DepthPerception> depth;
    EXPECT_TRUE(pmt::DepthPerception::Create(w.rig->frame, w.rig->profile.playArea, &w.catalog, {}, &depth));
    std::unique_ptr<pmt::CardChannel> cards;
    EXPECT_TRUE(pmt::CardChannel::Create(w.rig->frame, &w.catalog, {}, &cards));
    pmt::TrackManager tm;
    pmt::PerceptionFrame pf;
    pmt::CardFrame cf;
    pmt::Frame f;
    RunResult run;
    std::vector<pmt_object_t> buf(64);
    for (int i = 0; i < frames; ++i) {
        s.RenderFrame(i, &f);
        depth->Process(f.depthMm.data(), f.width, f.height, &pf);
        cards->Process(f.ir.data(), f.width, f.height, &depth->channel(), &cf);
        const int64_t t0 = pmt::SteadyNowUs();
        const int n = tm.Update(pf.candidates, true, cf.cards, true, pf.zones, f.deviceTimestampUs, buf.data(), 64);
        run.fusionMsMax = std::max(run.fusionMsMax, double(pmt::SteadyNowUs() - t0) / 1000.0);
        run.cardMsMax = std::max(run.cardMsMax, cf.ms);
        run.depthMsMax = std::max(run.depthMsMax, pf.depth.totalMs);
        Frame1 fr;
        fr.idx = i;
        fr.tMs = static_cast<double>(f.deviceTimestampUs) / 1000.0;
        fr.objs.assign(buf.begin(), buf.begin() + n);
        fr.depthCands = pf.candidates;
        fr.cardCands = cf.cards;
        fr.truth = s.Truth(i);
        run.frames.push_back(std::move(fr));
    }
    return run;
}

const pmt_object_t* FindObj(const Frame1& f, const char* type, int instance = -1) {
    for (const pmt_object_t& o : f.objs)
        if (std::string(o.typeId) == type && (instance < 0 || o.instanceId == instance))
            return &o;
    return nullptr;
}

const char* StateName(int s) {
    static const char* n[] = {"APPEARING", "MOVING", "SETTLING", "PLACED", "OCCLUDED", "LIFTED", "REMOVED"};
    return s >= 0 && s < 7 ? n[s] : "?";
}

// Settled-jitter statistic: radial rms of the output about its mean over frames [a, b).
double Jitter(const RunResult& r, const char* type, int instance, int a, int b) {
    double mx = 0, my = 0;
    int n = 0;
    for (int i = a; i < b; ++i)
        if (const pmt_object_t* o = FindObj(r.frames[static_cast<size_t>(i)], type, instance)) {
            mx += o->x_mm;
            my += o->y_mm;
            ++n;
        }
    if (n < 5)
        return 1e9;
    mx /= n;
    my /= n;
    double v = 0;
    for (int i = a; i < b; ++i)
        if (const pmt_object_t* o = FindObj(r.frames[static_cast<size_t>(i)], type, instance))
            v += (o->x_mm - mx) * (o->x_mm - mx) + (o->y_mm - my) * (o->y_mm - my);
    return std::sqrt(v / n);
}

} // namespace

TEST(PMTrackScenario, CardPlacedBecomesPlacedWithin300msAndSettledJitterUnder0p3mm) {
    Scenario s(World::Get());
    const int c = s.AddCard(26, -200, 100, 30);
    s.Visible(c, 0.3); // put down at t = 0.3 s (frame 9)
    const RunResult r = RunScenario(s, 75);
    int firstSeen = -1, placed = -1;
    for (const Frame1& f : r.frames) {
        const pmt_object_t* o = FindObj(f, "card.fuel", 1);
        if (!o)
            continue;
        if (firstSeen < 0)
            firstSeen = f.idx;
        if (o->state == PMT_STATE_PLACED && placed < 0)
            placed = f.idx;
    }
    ASSERT_GE(firstSeen, 9);
    ASSERT_GE(placed, 0);
    // First sighting: the card channel sees it on the next full frame (<= 1 frame late); PLACED 300 ms later.
    const double placedAfterMs = r.frames[static_cast<size_t>(placed)].tMs - r.frames[static_cast<size_t>(firstSeen)].tMs;
    std::cout << "[scenario] card first seen frame " << firstSeen << ", PLACED after " << placedAfterMs << " ms\n";
    EXPECT_LE(placedAfterMs, 300.0 + 34.0);
    EXPECT_GE(placedAfterMs, 290.0);
    const double jit = Jitter(r, "card.fuel", 1, placed + 3, 75);
    const pmt_object_t* last = FindObj(r.frames.back(), "card.fuel", 1);
    ASSERT_NE(last, nullptr);
    std::cout << "[scenario] settled card: output jitter (radial rms) " << jit << " mm, pose error "
              << std::hypot(last->x_mm + 200, last->y_mm - 100) << " mm / " << AngDiff(last->theta_deg, 30) << " deg\n";
    EXPECT_LE(jit, 0.3);
    EXPECT_LE(std::hypot(last->x_mm + 200, last->y_mm - 100), 1.0);
    EXPECT_LE(AngDiff(last->theta_deg, 30), 0.5);
    EXPECT_EQ(last->team, -1);
    EXPECT_EQ(last->state, PMT_STATE_PLACED);
    // Timing of the individual stages.
    std::cout << "[scenario] max stage time: depth " << r.depthMsMax << " ms, cards " << r.cardMsMax << " ms, fusion " << r.fusionMsMax << " ms\n";
    EXPECT_LE(r.fusionMsMax, 2.0);
}

TEST(PMTrackScenario, SlideMovingThenPlacedWithVelocityAndOneFrameLag) {
    Scenario s(World::Get());
    const int c = s.AddCard(30, -300, -100, 10);
    s.MoveTo(c, 1.0, 1.5, 0, -100, 10); // 600 mm/s slide for half a second
    const RunResult r = RunScenario(s, 105);
    std::vector<int> states;
    int id = -1;
    double maxLagFrames = 0, vmax = 0;
    for (const Frame1& f : r.frames) {
        const pmt_object_t* o = FindObj(f, "card.ammo", 0);
        if (!o)
            continue;
        if (id < 0)
            id = o->trackId;
        EXPECT_EQ(o->trackId, id) << "frame " << f.idx;
        if (states.empty() || states.back() != static_cast<int>(o->state))
            states.push_back(o->state);
        // Steady part of the slide (after the filter speed-up): lag along the motion in frames.
        if (f.tMs > 1200 && f.tMs < 1500) {
            const double tx = f.truth[0].x;
            const double lagMm = tx - o->x_mm;
            maxLagFrames = std::max(maxLagFrames, lagMm / (600.0 / 30.0));
            vmax = std::max(vmax, static_cast<double>(o->vx_mm_s));
            EXPECT_NEAR(o->vx_mm_s, 600.0, 90.0) << "frame " << f.idx;
        }
    }
    std::cout << "[scenario] slide: states";
    for (int st : states)
        std::cout << " " << StateName(st);
    std::cout << ", steady-state lag " << maxLagFrames << " frames, peak vx " << vmax << " mm/s\n";
    ASSERT_GE(states.size(), 4u);
    EXPECT_EQ(states.front(), PMT_STATE_APPEARING);
    // ... SETTLING, PLACED, MOVING, SETTLING, PLACED
    EXPECT_EQ(states[1], PMT_STATE_SETTLING);
    EXPECT_EQ(states[2], PMT_STATE_PLACED);
    EXPECT_EQ(states[3], PMT_STATE_MOVING);
    EXPECT_EQ(states.back(), PMT_STATE_PLACED);
    EXPECT_LE(maxLagFrames, 1.0);
    const pmt_object_t* fin = FindObj(r.frames.back(), "card.ammo", 0);
    ASSERT_NE(fin, nullptr);
    EXPECT_LE(std::hypot(fin->x_mm - 0, fin->y_mm + 100), 1.0);
}

TEST(PMTrackScenario, ArmCoversCardThenLeavesSameIdBackAsPlaced) {
    Scenario s(World::Get());
    const int c = s.AddCard(31, 100, -100, 60);
    // An arm from the near long rail (y = -549) reaches over the card for 1.2 s (< 1.5 s grace).
    const int arm = s.AddArm(100, -300, 90, 500, 90, 120);
    s.Visible(arm, 1.0, 2.2);
    (void)c;
    const RunResult r = RunScenario(s, 100);
    int id = -1;
    int occludedFrames = 0;
    bool wasOccluded = false, backPlaced = false;
    for (const Frame1& f : r.frames) {
        const pmt_object_t* o = FindObj(f, "card.ammo", 1);
        if (!o) {
            EXPECT_LT(f.tMs, 100.0) << "track must exist from the start (card seen from frame 0), frame " << f.idx; // first frame is ROI-less
            continue;
        }
        if (id < 0)
            id = o->trackId;
        EXPECT_EQ(o->trackId, id);
        EXPECT_NE(o->state, PMT_STATE_LIFTED) << "frame " << f.idx;
        EXPECT_NE(o->state, PMT_STATE_REMOVED) << "frame " << f.idx;
        if (o->state == PMT_STATE_OCCLUDED) {
            ++occludedFrames;
            wasOccluded = true;
            EXPECT_NEAR(o->x_mm, 100.0, 1.5);
            EXPECT_NEAR(o->y_mm, -100.0, 1.5);
        }
        if (wasOccluded && o->state == PMT_STATE_PLACED && f.tMs > 2300)
            backPlaced = true;
    }
    std::cout << "[scenario] arm: occluded for " << occludedFrames << " frames (" << occludedFrames * 33.3 << " ms)\n";
    EXPECT_TRUE(wasOccluded);
    EXPECT_GE(occludedFrames, 28); // roughly the 1.2 s the arm was there
    EXPECT_TRUE(backPlaced);
    // Exactly one card object all along.
    for (const Frame1& f : r.frames)
        EXPECT_LE(f.objs.size(), 1u) << "frame " << f.idx;
}

TEST(PMTrackScenario, LiftedCardIsLiftedThenRemovedOnce) {
    Scenario s(World::Get());
    s.Visible(s.AddCard(28, 250, 150, 200), 0.0, 1.5);
    const RunResult r = RunScenario(s, 75);
    double liftedAt = -1, removedAt = -1;
    int removedReports = 0, lastSeenIdx = -1;
    for (const Frame1& f : r.frames) {
        const pmt_object_t* o = FindObj(f, "card.fuel", 3);
        if (!o)
            continue;
        lastSeenIdx = f.idx;
        if (o->state == PMT_STATE_LIFTED && liftedAt < 0)
            liftedAt = f.tMs;
        if (o->state == PMT_STATE_REMOVED) {
            ++removedReports;
            removedAt = f.tMs;
        }
    }
    std::cout << "[scenario] lift at 1500 ms: LIFTED at " << liftedAt << " ms, REMOVED at " << removedAt << " ms\n";
    EXPECT_NEAR(liftedAt, 1500.0 + 100.0 + 33.0, 120.0);
    EXPECT_NEAR(removedAt - liftedAt, 300.0, 70.0);
    EXPECT_EQ(removedReports, 1);
    EXPECT_EQ(r.frames.back().objs.size(), 0u);
    EXPECT_LT(lastSeenIdx, 74);
}

TEST(PMTrackScenario, ThreeCardsAndABookWithTypesTeamsInstancesAndACardOnTheBook) {
    World& w = World::Get();
    Scenario s(w);
    s.AddBook(150, -50, 25);                 // 210 x 150 x 30
    s.AddCard(22, -500, 200, 15);            // card on the table
    s.AddCard(33, 450, -250, 300);           // another type, on the table
    s.AddCard(36, 150 + 20, -50 + 10, 70);   // on top of the book: two objects, not one
    const pmt::GlyphEntry* g36 = w.catalog.FindGlyph(36);
    ASSERT_NE(g36, nullptr);
    const RunResult r = RunScenario(s, 75);
    const Frame1& last = r.frames.back();
    ASSERT_EQ(last.objs.size(), 4u);
    std::map<int, int> idOf;
    for (const Frame1& f : r.frames)
        if (f.objs.size() == 4)
            for (const pmt_object_t& o : f.objs) {
                if (!idOf.count(o.instanceId * 100 + static_cast<int>(o.cls)))
                    idOf[o.instanceId * 100 + static_cast<int>(o.cls)] = o.trackId;
                EXPECT_EQ(idOf[o.instanceId * 100 + static_cast<int>(o.cls)], o.trackId); // stable ids
            }
    for (const auto& t : last.truth) {
        if (t.kind == pmt_test::Kind::Card) {
            const pmt_object_t* o = FindObj(last, t.typeId.c_str(), t.instance);
            ASSERT_NE(o, nullptr) << t.typeId << " " << t.instance;
            EXPECT_EQ(o->cls, PMT_CLASS_CARD);
            EXPECT_EQ(o->team, t.team);
            EXPECT_EQ(o->state, PMT_STATE_PLACED);
            const double ep = std::hypot(o->x_mm - t.x, o->y_mm - t.y);
            std::cout << "[scenario] " << t.typeId << "#" << t.instance << " team " << o->team << " z " << t.z << ": pos err " << ep
                      << " mm, angle err " << AngDiff(o->theta_deg, t.thetaDeg) << " deg\n";
            EXPECT_LE(ep, 1.0);
            EXPECT_LE(AngDiff(o->theta_deg, t.thetaDeg), 0.5);
        } else if (t.kind == pmt_test::Kind::Book) {
            const pmt_object_t* o = FindObj(last, "book.generic");
            ASSERT_NE(o, nullptr);
            EXPECT_EQ(o->cls, PMT_CLASS_BOOK);
            EXPECT_EQ(o->state, PMT_STATE_PLACED);
            EXPECT_LE(std::hypot(o->x_mm - t.x, o->y_mm - t.y), 1.5);
            EXPECT_LE(AngDiff(o->theta_deg, t.thetaDeg, 180.0), 1.0);
        }
    }
    // The card on the book is its own object with the right team/instance from the catalogue.
    const pmt_object_t* top = FindObj(last, g36->typeId.c_str(), g36->instance);
    ASSERT_NE(top, nullptr);
    EXPECT_EQ(top->team, g36->team);
}

TEST(PMTrackScenario, FarCornerBookAngleErrorIsUnderOneDegreeAfterFiltering) {
    Scenario s(World::Get());
    s.AddBook(900, -400, 25); // far corner of the table (previous agent saw 2.1 deg raw here)
    const RunResult r = RunScenario(s, 75);
    double rawWorst = 0, rawSum2 = 0, filtWorst = 0, filtSum2 = 0;
    int nRaw = 0, nFilt = 0, placed = -1;
    for (const Frame1& f : r.frames) {
        for (const auto& c : f.depthCands)
            if (f.idx >= 15) {
                const double e = AngDiff(c.thetaDeg, 25, 180.0);
                rawWorst = std::max(rawWorst, e);
                rawSum2 += e * e;
                ++nRaw;
            }
        const pmt_object_t* o = FindObj(f, "book.generic");
        if (o && o->state == PMT_STATE_PLACED && placed < 0)
            placed = f.idx;
        if (o && f.idx >= 15) {
            const double e = AngDiff(o->theta_deg, 25, 180.0);
            filtWorst = std::max(filtWorst, e);
            filtSum2 += e * e;
            ++nFilt;
        }
    }
    ASSERT_GT(nFilt, 30);
    std::cout << "[scenario] far-corner book: angle error raw worst " << rawWorst << " deg (rms " << std::sqrt(rawSum2 / nRaw) << "), filtered worst "
              << filtWorst << " deg (rms " << std::sqrt(filtSum2 / nFilt) << "); PLACED at frame " << placed << "\n";
    EXPECT_LE(filtWorst, 1.0);
    EXPECT_LT(filtWorst, rawWorst);
    EXPECT_GE(placed, 0);
    const pmt_object_t* o = FindObj(r.frames.back(), "book.generic");
    ASSERT_NE(o, nullptr);
    std::cout << "[scenario] far-corner book: settled pos error " << std::hypot(o->x_mm - 900, o->y_mm + 400) << " mm, jitter "
              << Jitter(r, "book.generic", -1, 45, 75) << " mm\n";
    EXPECT_LE(Jitter(r, "book.generic", -1, 45, 75), 0.3);
}

// ============================================================================ end to end (TrackerCore)

namespace {

struct Snap {
    std::vector<pmt_object_t> objs;
};

// Replays a scenario session (depth + mono streams) through TrackerCore and returns every snapshot.
std::vector<Snap> ReplayScenario(Scenario& s, int frames, int depthEvery, pmt::TrackerCore::PerceptionSummary* lastSummary = nullptr) {
    const auto dirPath = std::filesystem::temp_directory_path() /
                         ("pmtrack_e2e_cards_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    s.WriteSession(dirPath.string(), frames, depthEvery);
    pmt_config_t cfg;
    pmt_config_default(&cfg);
    std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "%s?fast", dirPath.string().c_str());
    std::snprintf(cfg.rigProfilePath, sizeof cfg.rigProfilePath, "%s", World::Get().rigPath().c_str());
    std::snprintf(cfg.cataloguePath, sizeof cfg.cataloguePath, "%s", World::Get().catalogPath().c_str());
    pmt::TrackerCore core(cfg);
    pmt_status_t st = PMT_OK;
    EXPECT_TRUE(core.Init(&st));
    std::vector<Snap> snaps;
    core.SetSnapshotObserver([&](int64_t, int64_t, const pmt_object_t* o, int32_t n) {
        Snap sn;
        sn.objs.assign(o, o + n);
        snaps.push_back(std::move(sn));
    });
    EXPECT_TRUE(core.Start(&st));
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(120);
    while (core.Stats().deviceState != 2 && std::chrono::steady_clock::now() < end)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    core.Stop();
    if (lastSummary)
        *lastSummary = core.LastPerception();
    std::error_code ec;
    std::filesystem::remove_all(dirPath, ec);
    return snaps;
}

const pmt_object_t* Find(const Snap& s, const char* type, int instance = -1) {
    for (const pmt_object_t& o : s.objs)
        if (std::string(o.typeId) == type && (instance < 0 || o.instanceId == instance))
            return &o;
    return nullptr;
}

} // namespace

TEST(PMTrackEndToEndCards, ReplayedSessionWithCardsBookAndArmThroughTrackerCore) {
    Scenario s(World::Get());
    s.AddBook(-300, 100, 25);                 // book.generic
    s.AddCard(22, 200, -100, 40);             // card on the table (the arm will cover it)
    s.AddCard(36, -300 + 15, 100 + 5, 70);    // card on the book
    s.AddCard(47, -900, 450, 0);              // corner marker: never an object
    const int arm = s.AddArm(200, -300, 90, 500, 90, 120);
    s.Visible(arm, 1.2, 2.0);
    pmt::TrackerCore::PerceptionSummary sum;
    const auto snaps = ReplayScenario(s, 90, 1, &sum);
    ASSERT_EQ(snaps.size(), 90u);
    // Never a corner-marker object, never more than the 3 real ones.
    for (const Snap& sn : snaps)
        EXPECT_LE(sn.objs.size(), 3u);
    const Snap& end = snaps.back();
    ASSERT_EQ(end.objs.size(), 3u);
    const pmt_object_t* book = Find(end, "book.generic");
    const pmt::GlyphEntry* g22 = World::Get().catalog.FindGlyph(22);
    const pmt_object_t* t22 = Find(end, g22->typeId.c_str(), g22->instance);
    const pmt::GlyphEntry* g36 = World::Get().catalog.FindGlyph(36);
    const pmt_object_t* t36 = Find(end, g36->typeId.c_str(), g36->instance);
    ASSERT_TRUE(book && t22 && t36);
    for (const pmt_object_t* o : {book, t22, t36})
        EXPECT_EQ(o->state, PMT_STATE_PLACED);
    EXPECT_EQ(t36->team, g36->team);
    EXPECT_LE(std::hypot(t22->x_mm - 200, t22->y_mm + 100), 0.5);
    EXPECT_LE(AngDiff(t22->theta_deg, 40), 0.5);
    EXPECT_LE(std::hypot(t36->x_mm - (-285), t36->y_mm - 105), 0.5); // on the book: the depth height corrected the parallax
    EXPECT_LE(std::hypot(book->x_mm + 300, book->y_mm - 100), 1.5);
    // The arm (frames 36..59) holds card 22 as OCCLUDED with the same id, which comes back PLACED.
    const int id22 = t22->trackId;
    int occluded = 0;
    for (size_t i = 0; i < snaps.size(); ++i) {
        const pmt_object_t* o = Find(snaps[i], g22->typeId.c_str(), g22->instance);
        if (o == nullptr)
            continue;
        EXPECT_EQ(o->trackId, id22);
        occluded += o->state == PMT_STATE_OCCLUDED;
    }
    EXPECT_GE(occluded, 15);
    EXPECT_EQ(snaps[88].objs.size(), 3u);
    // Perception summary: card channel ran, the corner marker is exposed separately for the C6 health check.
    EXPECT_TRUE(sum.cardsValid);
    ASSERT_EQ(sum.cornerMarkers.size(), 1u);
    EXPECT_EQ(sum.cornerMarkers[0].id, 47);
    EXPECT_NEAR(sum.cornerMarkers[0].center.x, -900, 1.0);
}

TEST(PMTrackEndToEndCards, IrEveryFrameDepthEverySecondFrameStillTracksBothChannels) {
    Scenario s(World::Get());
    s.AddBook(100, -150, 10);
    s.AddCard(30, -300, 200, 120);
    const auto snaps = ReplayScenario(s, 60, 2);
    ASSERT_EQ(snaps.size(), 60u);
    int bookId = -1;
    for (size_t i = 0; i < snaps.size(); ++i) {
        const pmt_object_t* b = Find(snaps[i], "book.generic");
        const pmt_object_t* c = Find(snaps[i], "card.ammo", 0);
        if (b) {
            if (bookId < 0)
                bookId = b->trackId;
            EXPECT_EQ(b->trackId, bookId);
            EXPECT_NE(b->state, PMT_STATE_LIFTED) << i; // IR-only frames must not make the book "missing"
            EXPECT_NE(b->state, PMT_STATE_OCCLUDED) << i;
        }
        if (i > 20) {
            ASSERT_NE(b, nullptr) << i;
            ASSERT_NE(c, nullptr) << i;
        }
    }
    ASSERT_EQ(snaps.back().objs.size(), 2u);
    EXPECT_EQ(Find(snaps.back(), "book.generic")->state, PMT_STATE_PLACED);
    EXPECT_EQ(Find(snaps.back(), "card.ammo", 0)->state, PMT_STATE_PLACED);
}

TEST(PMTrackEndToEndCards, ReplayIsDeterministic) {
    Scenario s(World::Get());
    s.AddBook(100, -150, 10);
    s.AddCard(30, -300, 200, 120);
    const int c = s.AddCard(31, 400, 100, 0);
    s.MoveTo(c, 0.5, 1.0, 500, 100, 30);
    const auto a = ReplayScenario(s, 36, 1), b = ReplayScenario(s, 36, 1);
    ASSERT_EQ(a.size(), b.size());
    for (size_t i = 0; i < a.size(); ++i) {
        ASSERT_EQ(a[i].objs.size(), b[i].objs.size()) << i;
        for (size_t k = 0; k < a[i].objs.size(); ++k)
            EXPECT_EQ(std::memcmp(&a[i].objs[k], &b[i].objs[k], sizeof(pmt_object_t)), 0) << i << "/" << k;
    }
}
