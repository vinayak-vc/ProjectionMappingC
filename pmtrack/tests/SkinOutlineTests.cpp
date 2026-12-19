// SKIN-01: exact object outlines. Grid tracing, the silhouette channel's outlines on synthetic IR frames,
// the tracker's outline frame and freeze rule, and the /pm/v1/outline OSC message.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <random>

#include "PMTrack/Perception/SilhouetteChannel.h"
#include "PMTrack/Pipeline/TrackerCore.h"
#include "PMTrack/Tracking/TrackManager.h"
#include "Osc.h"
#include "Protocol.h"

namespace {

constexpr double kPi = 3.14159265358979323846;

double SignedArea(const std::vector<pmt::Vec2>& p) {
    double a = 0.0;
    for (size_t i = 0; i < p.size(); ++i) {
        const pmt::Vec2& u = p[i];
        const pmt::Vec2& v = p[(i + 1) % p.size()];
        a += u.x * v.y - v.x * u.y;
    }
    return a / 2.0;
}

bool Inside(const std::vector<pmt::Vec2>& poly, double x, double y) {
    bool in = false;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
        if ((poly[i].y > y) != (poly[j].y > y) &&
            x < (poly[j].x - poly[i].x) * (y - poly[i].y) / (poly[j].y - poly[i].y) + poly[i].x)
            in = !in;
    return in;
}

// Distance from a point to the boundary of an axis-aligned rectangle [x0, x1] x [y0, y1] (point near it).
double DistToRect(const pmt::Vec2& p, double x0, double y0, double x1, double y1) {
    const double dx = std::min(std::abs(p.x - x0), std::abs(p.x - x1));
    const double dy = std::min(std::abs(p.y - y0), std::abs(p.y - y1));
    const bool inX = p.x >= x0 - 1e-9 && p.x <= x1 + 1e-9, inY = p.y >= y0 - 1e-9 && p.y <= y1 + 1e-9;
    if (inX && inY)
        return std::min(dx, dy);
    if (inX)
        return dy;
    if (inY)
        return dx;
    return std::hypot(dx, dy);
}

std::vector<uint8_t> Mask(int cols, int rows, const std::vector<std::array<int, 4>>& rects) {
    std::vector<uint8_t> m(static_cast<size_t>(cols) * static_cast<size_t>(rows), 0);
    for (const auto& r : rects) // x0, y0, x1, y1 (cells, exclusive end)
        for (int y = r[1]; y < r[3]; ++y)
            for (int x = r[0]; x < r[2]; ++x)
                m[static_cast<size_t>(y) * static_cast<size_t>(cols) + static_cast<size_t>(x)] = 255;
    return m;
}

} // namespace

TEST(PMTrackOutline, TracesARectangleOnTheCellEdges) {
    const auto m = Mask(60, 40, {{10, 5, 30, 15}});
    const auto poly = pmt::TraceGridOutline(m.data(), 60, 40, 4.0, {100.0, -50.0}, 0, 64, 2.0);
    ASSERT_GE(poly.size(), 4u);
    EXPECT_LE(poly.size(), 8u);
    EXPECT_GT(SignedArea(poly), 0.0) << "counter-clockwise";
    EXPECT_NEAR(SignedArea(poly), 80.0 * 40.0, 80.0 * 40.0 * 0.04);
    for (const auto& p : poly)
        EXPECT_LT(DistToRect(p, 140.0, -30.0, 220.0, 10.0), 1.5) << p.x << ", " << p.y;
}

TEST(PMTrackOutline, KeepsConcaveShapesClosesSmallGapsAndRespectsThePointLimit) {
    // An L: a 30x8 bar and an 8x30 bar sharing a corner.
    const auto l = Mask(60, 60, {{10, 10, 40, 18}, {10, 10, 18, 40}});
    const auto poly = pmt::TraceGridOutline(l.data(), 60, 60, 4.0, {0.0, 0.0}, 0, 64, 2.0);
    ASSERT_GE(poly.size(), 6u);
    EXPECT_TRUE(Inside(poly, 150.0, 55.0));  // in the horizontal arm
    EXPECT_TRUE(Inside(poly, 55.0, 150.0));  // in the vertical arm
    EXPECT_FALSE(Inside(poly, 120.0, 120.0)) << "the notch of the L must stay outside";
    // Two pieces 2 cells apart become one outline with a closing radius of 2 cells; without closing only the larger.
    const auto two = Mask(60, 40, {{10, 10, 20, 20}, {22, 10, 30, 20}});
    const auto joined = pmt::TraceGridOutline(two.data(), 60, 40, 4.0, {0.0, 0.0}, 2, 64, 2.0);
    EXPECT_TRUE(Inside(joined, 84.0, 60.0)) << "the gap is bridged";
    const auto largest = pmt::TraceGridOutline(two.data(), 60, 40, 4.0, {0.0, 0.0}, 0, 64, 2.0);
    EXPECT_FALSE(Inside(largest, 100.0, 60.0));
    // A disc needs many points; the limit holds by raising the tolerance.
    std::vector<uint8_t> disc(100 * 100, 0);
    for (int y = 0; y < 100; ++y)
        for (int x = 0; x < 100; ++x)
            if (std::hypot(x - 50.0, y - 50.0) < 40.0)
                disc[static_cast<size_t>(y) * 100 + static_cast<size_t>(x)] = 255;
    const auto fine = pmt::TraceGridOutline(disc.data(), 100, 100, 4.0, {0.0, 0.0}, 0, 64, 0.5);
    const auto coarse = pmt::TraceGridOutline(disc.data(), 100, 100, 4.0, {0.0, 0.0}, 0, 8, 0.5);
    EXPECT_LE(fine.size(), 64u);
    EXPECT_GT(fine.size(), 12u);
    ASSERT_GE(coarse.size(), 3u);
    EXPECT_LE(coarse.size(), 8u);
    EXPECT_TRUE(pmt::TraceGridOutline(disc.data(), 100, 100, 4.0, {0.0, 0.0}, 0, 2, 0.5).empty());
    std::vector<uint8_t> empty(100, 0);
    EXPECT_TRUE(pmt::TraceGridOutline(empty.data(), 10, 10, 4.0, {0.0, 0.0}, 0, 64, 2.0).empty());
}

TEST(PMTrackOutline, LocalFrameRoundTrip) {
    const std::vector<pmt::Vec2> table{{110.0, 20.0}, {90.0, 40.0}, {80.0, 0.0}};
    const auto local = pmt::ToLocalFrame(table, 100.0, 20.0, 90.0);
    EXPECT_NEAR(local[0].x, 0.0, 1e-9); // (10, 0) in the table is -Y in a frame turned by 90 deg
    EXPECT_NEAR(local[0].y, -10.0, 1e-9);
    EXPECT_NEAR(local[1].x, 20.0, 1e-9);
    EXPECT_NEAR(local[1].y, 10.0, 1e-9);
}

namespace {

// Synthetic IR on the sim rig (as in SilhouetteTests): bright projection, dark rectangles, IR dots, noise.
struct Sim {
    std::shared_ptr<const pmt::RigContext> rig;
    Sim() {
        pmt::Result r = pmt::RigContext::Load(std::string(PMTRACK_TEST_DATA_DIR) + "/rigs/sim-pooltable-8ft.json", &rig);
        EXPECT_TRUE(r) << r.message;
    }
};
Sim& S() {
    static Sim s;
    return s;
}
struct Rect {
    double x, y, thetaDeg, longMm, shortMm;
    bool Contains(double tx, double ty) const {
        const double a = thetaDeg * kPi / 180.0, dx = tx - x, dy = ty - y;
        const double u = dx * std::cos(a) + dy * std::sin(a), w = -dx * std::sin(a) + dy * std::cos(a);
        return std::abs(u) <= longMm / 2 && std::abs(w) <= shortMm / 2;
    }
};
std::vector<uint8_t> Ir(const std::vector<Rect>& objects) {
    const pmt::TableFrame& f = S().rig->frame;
    std::vector<uint8_t> img(static_cast<size_t>(f.width()) * static_cast<size_t>(f.height()));
    std::mt19937 rng(7);
    std::uniform_int_distribution<int> noise(-6, 6), dot(0, 99);
    for (int y = 0; y < f.height(); ++y)
        for (int x = 0; x < f.width(); ++x) {
            int v = 200;
            pmt::Vec2 t;
            if (f.PixelToTable({static_cast<double>(x), static_cast<double>(y)}, 0.0, &t))
                for (const Rect& o : objects)
                    if (o.Contains(t.x, t.y))
                        v = 35;
            v += noise(rng);
            if (dot(rng) == 0)
                v += 60;
            img[static_cast<size_t>(y) * static_cast<size_t>(f.width()) + static_cast<size_t>(x)] =
                static_cast<uint8_t>(std::clamp(v, 0, 255));
        }
    return img;
}
std::vector<pmt::Vec2> ToTable(const pmt::ObjectCandidate& c) {
    const double a = c.thetaDeg * kPi / 180.0, cs = std::cos(a), sn = std::sin(a);
    std::vector<pmt::Vec2> out;
    for (const pmt::Vec2& p : c.outline)
        out.push_back({c.x + cs * p.x - sn * p.y, c.y + sn * p.x + cs * p.y});
    return out;
}

} // namespace

TEST(PMTrackOutline, SilhouetteCandidatesCarryTheirExactShape) {
    std::unique_ptr<pmt::SilhouetteChannel> ch;
    ASSERT_TRUE(pmt::SilhouetteChannel::Create(S().rig->frame, S().rig->profile.playArea, {}, &ch));
    const int w = S().rig->frame.width(), h = S().rig->frame.height();
    // A rotated phone-sized rectangle and an L made of two overlapping bars.
    const Rect phone{250.0, -150.0, 30.0, 150.0, 75.0};
    const Rect barA{-300.0, 100.0, 0.0, 200.0, 40.0}, barB{-380.0, 180.0, 0.0, 40.0, 200.0};
    const auto ir = Ir({phone, barA, barB});
    std::vector<pmt::ObjectCandidate> out;
    ASSERT_TRUE(ch->Process(ir.data(), w, h, &out));
    ASSERT_EQ(out.size(), 2u);
    const pmt::ObjectCandidate& p = out[0].x > 0 ? out[0] : out[1];
    const pmt::ObjectCandidate& l = out[0].x > 0 ? out[1] : out[0];
    ASSERT_GE(p.outline.size(), 4u);
    ASSERT_LE(p.outline.size(), 64u);
    const auto pt = ToTable(p);
    EXPECT_NEAR(std::abs(SignedArea(pt)), 150.0 * 75.0, 150.0 * 75.0 * 0.12);
    EXPECT_GT(SignedArea(pt), 0.0);
    // Every outline point lies near the true rectangle edge (in the rectangle's own frame).
    for (const pmt::Vec2& q : pt) {
        const double a = phone.thetaDeg * kPi / 180.0, dx = q.x - phone.x, dy = q.y - phone.y;
        const pmt::Vec2 r{dx * std::cos(a) + dy * std::sin(a), -dx * std::sin(a) + dy * std::cos(a)};
        EXPECT_LT(DistToRect(r, -75.0, -37.5, 75.0, 37.5), 6.0) << q.x << ", " << q.y;
    }
    const auto lt = ToTable(l);
    EXPECT_TRUE(Inside(lt, -250.0, 100.0)) << "horizontal bar";
    EXPECT_TRUE(Inside(lt, -380.0, 230.0)) << "vertical bar";
    EXPECT_FALSE(Inside(lt, -300.0, 200.0)) << "the notch of the L is not part of the object";
    EXPECT_NEAR(std::abs(SignedArea(lt)), 200.0 * 40.0 + 40.0 * 200.0 - 40.0 * 40.0, 1400.0);
    // No outline when disabled.
    pmt::SilhouetteConfig off;
    off.outlineMaxPoints = 0;
    ASSERT_TRUE(pmt::SilhouetteChannel::Create(S().rig->frame, S().rig->profile.playArea, off, &ch));
    ASSERT_TRUE(ch->Process(ir.data(), w, h, &out));
    for (const auto& c : out)
        EXPECT_TRUE(c.outline.empty());
}

namespace {
pmt::ObjectCandidate Cand(double x, double y, double th, const std::vector<pmt::Vec2>& tableShape) {
    pmt::ObjectCandidate c;
    c.cls = PMT_CLASS_BOOK;
    c.typeId = "object.generic";
    c.x = x;
    c.y = y;
    c.thetaDeg = th;
    c.longMm = 100.0;
    c.shortMm = 50.0;
    c.confidence = 0.6;
    c.outline = pmt::ToLocalFrame(tableShape, x, y, th);
    return c;
}
std::vector<pmt::Vec2> Box(double cx, double cy, double half) {
    return {{cx - half, cy - half}, {cx + half, cy - half}, {cx + half, cy + half}, {cx - half, cy + half}};
}
} // namespace

TEST(PMTrackOutline, TrackerReportsTheOutlineInItsPoseFrameAndFreezesItWhilePlaced) {
    pmt::TrackManager tm;
    pmt_object_t objs[8];
    int64_t ts = 1'000'000;
    const auto shape = Box(100.0, 50.0, 40.0);
    int n = 0;
    // Candidate theta 179 deg: the track reports a theta near 179 or, after wrapping, near 0 - either way the
    // reported pose plus the outline must reproduce the table shape.
    for (int i = 0; i < 30; ++i, ts += 33'333)
        n = tm.Update({Cand(100.0, 50.0, i % 2 ? 179.5 : 0.3, shape)}, true, {}, false, {}, ts, objs, 8);
    ASSERT_EQ(n, 1);
    EXPECT_EQ(objs[0].state, PMT_STATE_PLACED);
    uint32_t v1 = 0;
    const std::vector<pmt::Vec2>* o = tm.Outline(objs[0].trackId, &v1);
    ASSERT_NE(o, nullptr);
    EXPECT_NE(v1, 0u);
    const double a = objs[0].theta_deg * kPi / 180.0;
    for (const pmt::Vec2& p : *o) {
        const pmt::Vec2 t{objs[0].x_mm + std::cos(a) * p.x - std::sin(a) * p.y, objs[0].y_mm + std::sin(a) * p.x + std::cos(a) * p.y};
        double best = 1e9;
        for (const auto& q : shape)
            best = std::min(best, std::hypot(q.x - t.x, q.y - t.y));
        EXPECT_LT(best, 1.5) << t.x << ", " << t.y;
    }
    // While PLACED a changed shape is taken at most every 500 ms.
    const auto bigger = Box(100.0, 50.0, 45.0);
    n = tm.Update({Cand(100.0, 50.0, 0.3, bigger)}, true, {}, false, {}, ts, objs, 8);
    uint32_t v2 = 0;
    ASSERT_NE(tm.Outline(objs[0].trackId, &v2), nullptr);
    EXPECT_EQ(v2, v1) << "frozen within the refresh period";
    for (int i = 0; i < 20; ++i) {
        ts += 33'333;
        n = tm.Update({Cand(100.0, 50.0, 0.3, bigger)}, true, {}, false, {}, ts, objs, 8);
    }
    ASSERT_NE(tm.Outline(objs[0].trackId, &v2), nullptr);
    EXPECT_NE(v2, v1) << "taken after the refresh period";
    uint32_t v3 = 0;
    for (int i = 0; i < 20; ++i) {
        ts += 33'333;
        n = tm.Update({Cand(100.0, 50.0, 0.3, bigger)}, true, {}, false, {}, ts, objs, 8);
    }
    ASSERT_NE(tm.Outline(objs[0].trackId, &v3), nullptr);
    EXPECT_EQ(v3, v2) << "an unchanged shape keeps its version";
    EXPECT_EQ(tm.Outline(objs[0].trackId + 99, nullptr), nullptr);
}

TEST(PMTrackOutline, OscOutlineRoundTripAndValidation) {
    namespace proto = pmt::service::proto;
    std::vector<float> xy;
    for (int i = 0; i < 20; ++i) {
        xy.push_back(static_cast<float>(i) * 1.5f);
        xy.push_back(-static_cast<float>(i));
    }
    const auto bundles = proto::BuildOutlineBundles(7, 42, xy);
    ASSERT_EQ(bundles.size(), 1u);
    std::vector<pmt::osc::Message> msgs;
    ASSERT_TRUE(pmt::osc::Decode(bundles[0].data(), bundles[0].size(), {}, &msgs));
    ASSERT_EQ(msgs.size(), 4u); // 6 + 6 + 6 + 2 points
    std::vector<float> back;
    for (const auto& m : msgs) {
        EXPECT_LE(m.args.size(), 16u) << "every v1 client decodes at most 16 arguments";
        int32_t id = 0, ver = 0, first = 0, total = 0;
        ASSERT_TRUE(proto::ParseOutline(m, &id, &ver, &first, &total, &back));
        EXPECT_EQ(id, 7);
        EXPECT_EQ(ver, 42);
        EXPECT_EQ(total, 20);
    }
    EXPECT_EQ(back, xy);
    // 64 points still fit one datagram; 2 or 65 points are refused; malformed parts are rejected.
    std::vector<float> big(128, 1.0f);
    EXPECT_EQ(proto::BuildOutlineBundles(1, 1, big).size(), 1u);
    EXPECT_TRUE(proto::BuildOutlineBundles(1, 1, std::vector<float>(4, 0.0f)).empty());
    EXPECT_TRUE(proto::BuildOutlineBundles(1, 1, std::vector<float>(130, 0.0f)).empty());
    using pmt::osc::Arg;
    std::vector<float> tmp;
    int32_t a = 0, b = 0, c = 0, d = 0;
    pmt::osc::Message bad{"/pm/v1/outline", {Arg::Int(1), Arg::Int(1), Arg::Int(18), Arg::Int(20), Arg::Float(0), Arg::Float(0),
                                             Arg::Float(0), Arg::Float(0), Arg::Float(0), Arg::Float(0)}};
    EXPECT_FALSE(proto::ParseOutline(bad, &a, &b, &c, &d, &tmp)) << "points beyond the total";
    bad.args[2] = Arg::Int(0);
    bad.args[5] = Arg::Int(3);
    EXPECT_FALSE(proto::ParseOutline(bad, &a, &b, &c, &d, &tmp)) << "non-float coordinate";
    bad.args[5] = Arg::Float(std::nanf(""));
    EXPECT_FALSE(proto::ParseOutline(bad, &a, &b, &c, &d, &tmp)) << "NaN";
    EXPECT_TRUE(tmp.empty());
}
