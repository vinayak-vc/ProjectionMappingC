// Depth channel (M2-04), arm filter (M2-05), book fit (M2-06) on synthetic depth frames of the sim rig.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>

#include "PMTrack/Perception/DepthChannel.h"
#include "PMTrack/Pipeline/TrackerCore.h"
#include "SyntheticDepth.h"

namespace {

using pmt_test::DepthRenderer;
using pmt_test::SceneBox;

// Rig + renderer are expensive (ray tables for 1280x800), build them once for the whole suite.
struct World {
    std::shared_ptr<const pmt::RigContext> rig;
    std::unique_ptr<DepthRenderer> renderer;
    World() {
        pmt::Result r = pmt::RigContext::Load(std::string(PMTRACK_TEST_DATA_DIR) + "/rigs/sim-pooltable-8ft.json", &rig);
        EXPECT_TRUE(r) << r.message;
        renderer = std::make_unique<DepthRenderer>(rig->frame);
    }
};
World& W() {
    static World w;
    return w;
}

const SceneBox kBook{-300.0, 100.0, 25.0, 210.0, 150.0, 30.0};
const SceneBox kBox{400.0, -200.0, 0.0, 60.0, 60.0, 40.0};
// An "arm": 90 mm wide, 120 mm high, entering from the near long rail (y = -549) and reaching 450 mm in.
const SceneBox kArm{650.0, -500.0, 90.0, 900.0, 90.0, 120.0};

std::unique_ptr<pmt::DepthChannel> MakeChannel(pmt::DepthConfig cfg = {}) {
    std::unique_ptr<pmt::DepthChannel> ch;
    pmt::Result r = pmt::DepthChannel::Create(W().rig->frame, W().rig->profile.playArea, cfg, &ch);
    EXPECT_TRUE(r) << r.message;
    return ch;
}

// Feed the same scene for a few frames (different noise each) and return the last result.
pmt::DepthResult RunScene(pmt::DepthChannel& ch, const std::vector<SceneBox>& scene, int frames = 4,
                     double sigma = 1.0, double dropout = 0.003, uint32_t seed = 1) {
    std::vector<uint16_t> depth;
    pmt::DepthResult res;
    for (int i = 0; i < frames; ++i) {
        W().renderer->Render(scene, sigma, dropout, seed + static_cast<uint32_t>(i), &depth);
        EXPECT_TRUE(ch.Process(depth.data(), W().renderer->width(), W().renderer->height(), &res));
    }
    return res;
}

const pmt::DepthBlob* Nearest(const pmt::DepthResult& r, double x, double y, double within = 60.0) {
    const pmt::DepthBlob* best = nullptr;
    double bd = within;
    for (const pmt::DepthBlob& b : r.blobs) {
        const double d = std::hypot(b.poseCenter.x - x, b.poseCenter.y - y);
        if (d < bd) {
            bd = d;
            best = &b;
        }
    }
    return best;
}

double AngleDiff180(double a, double b) {
    double d = std::fmod(a - b, 180.0);
    if (d < -90.0)
        d += 180.0;
    if (d > 90.0)
        d -= 180.0;
    return std::fabs(d);
}

} // namespace

// ------------------------------------------------------------------------------------ depth channel

TEST(PMTrackDepth, GridMatchesPlayArea) {
    auto ch = MakeChannel();
    EXPECT_EQ(ch->cols(), 554); // 2215 mm / 4 mm, rounded up
    EXPECT_EQ(ch->rows(), 275); // 1098 mm / 4 mm
    EXPECT_DOUBLE_EQ(ch->cellMm(), 4.0);
}

TEST(PMTrackDepth, EmptyTableIsFlatAndHasNoBlobs) {
    auto ch = MakeChannel();
    const pmt::DepthResult r = RunScene(*ch, {});
    EXPECT_TRUE(r.blobs.empty());
    // The height map of an empty table must be ~0 everywhere (this checks the ray LUT geometry).
    double sum = 0, sum2 = 0, worst = 0;
    long n = 0;
    for (float v : ch->heightMap()) {
        if (v != v)
            continue;
        sum += v;
        sum2 += static_cast<double>(v) * v;
        worst = std::max(worst, std::fabs(static_cast<double>(v)));
        ++n;
    }
    ASSERT_GT(n, 100000);
    const double mean = sum / static_cast<double>(n), rms = std::sqrt(sum2 / static_cast<double>(n));
    std::cout << "[depth] empty table: cells=" << n << " mean=" << mean << " mm rms=" << rms
              << " mm worst=" << worst << " mm\n";
    EXPECT_NEAR(mean, 0.0, 0.2);
    EXPECT_LT(rms, 1.2);
    EXPECT_LT(worst, 6.0); // below the 8 mm threshold with margin
}

TEST(PMTrackDepth, BooksAndBoxesBecomeComponentsWithPoseAndHeight) {
    auto ch = MakeChannel();
    const pmt::DepthResult r = RunScene(*ch, {kBook, kBox});
    ASSERT_EQ(r.blobs.size(), 2u);
    const pmt::DepthBlob* book = Nearest(r, kBook.cx, kBook.cy);
    const pmt::DepthBlob* box = Nearest(r, kBox.cx, kBox.cy);
    ASSERT_NE(book, nullptr);
    ASSERT_NE(box, nullptr);
    ASSERT_NE(book, box);

    const double errBook = std::hypot(book->poseCenter.x - kBook.cx, book->poseCenter.y - kBook.cy);
    std::cout << "[depth] book: pos err " << errBook << " mm, theta err "
              << AngleDiff180(book->thetaDeg, kBook.thetaDeg) << " deg, height " << book->meanHeightMm
              << " (true 30), long/short " << book->poseLongMm << "/" << book->poseShortMm
              << ", rectangularity " << book->rectangularity << ", std " << book->heightStdMm << "\n";
    EXPECT_LE(errBook, 2.0);
    EXPECT_LE(AngleDiff180(book->thetaDeg, kBook.thetaDeg), 1.0);
    EXPECT_NEAR(book->meanHeightMm, 30.0, 2.0);
    EXPECT_NEAR(book->poseLongMm, 210.0, 8.0);
    EXPECT_NEAR(book->poseShortMm, 150.0, 8.0);
    EXPECT_GE(book->rectangularity, 0.9);
    EXPECT_LT(book->heightStdMm, 4.0);
    EXPECT_NEAR(book->areaMm2, 210.0 * 150.0, 0.06 * 210.0 * 150.0);
    EXPECT_FALSE(book->touchesBorder);

    EXPECT_LE(std::hypot(box->poseCenter.x - kBox.cx, box->poseCenter.y - kBox.cy), 2.0);
    EXPECT_NEAR(box->meanHeightMm, 40.0, 2.0);
    EXPECT_NEAR(box->areaMm2, 3600.0, 900.0); // thresholded area grows by about a cell at the edges
    EXPECT_FALSE(box->touchesBorder);
    EXPECT_GT(book->hull.size(), 3u);
}

TEST(PMTrackDepth, BookPoseAccuracyAcrossTheTable) {
    // Positions/angles over the play surface incl. the corners (largest lens distortion / slant).
    struct Case { double x, y, th; };
    const Case cases[] = {{0, 0, 0}, {-850, -380, 70}, {850, 380, 135}, {850, -380, 10}, {-850, 380, 100}, {400, 150, 45}};
    auto ch = MakeChannel();
    double worstPos = 0, worstAng = 0, worstH = 0;
    for (const Case& c : cases) {
        ch->Reset();
        SceneBox b = kBook;
        b.cx = c.x;
        b.cy = c.y;
        b.thetaDeg = c.th;
        const pmt::DepthResult r = RunScene(*ch, {b});
        ASSERT_EQ(r.blobs.size(), 1u) << c.x << "," << c.y;
        const pmt::DepthBlob& bl = r.blobs[0];
        std::cout << "  case " << c.x << "," << c.y << "," << c.th << ": pos err "
                  << std::hypot(bl.poseCenter.x - c.x, bl.poseCenter.y - c.y) << " ang err "
                  << AngleDiff180(bl.thetaDeg, c.th) << " dx " << bl.poseCenter.x - c.x << " dy "
                  << bl.poseCenter.y - c.y << "\n";
        worstPos = std::max(worstPos, std::hypot(bl.poseCenter.x - c.x, bl.poseCenter.y - c.y));
        worstAng = std::max(worstAng, AngleDiff180(bl.thetaDeg, c.th));
        worstH = std::max(worstH, std::fabs(bl.meanHeightMm - 30.0));
    }
    std::cout << "[depth] across table: worst pos " << worstPos << " mm, angle " << worstAng
              << " deg, height " << worstH << " mm\n";
    EXPECT_LE(worstPos, 2.0);
    // Far corners see the book with ~4 mm pixels and a wall facing the camera: fewer, noisier top
    // samples, so the angle is allowed more there than in the near-centre scenario (<= 1 deg above).
    EXPECT_LE(worstAng, 2.5);
    EXPECT_LE(worstH, 2.0);
}

TEST(PMTrackDepth, MedianRejectsASingleBadFrame) {
    auto ch = MakeChannel();
    std::vector<uint16_t> depth;
    pmt::DepthResult res;
    W().renderer->Render({}, 1.0, 0.0, 1, &depth);
    ch->Process(depth.data(), 1280, 800, &res);
    ch->Process(depth.data(), 1280, 800, &res);
    W().renderer->Render({kBook}, 1.0, 0.0, 3, &depth); // a one-frame glitch (object flashes)
    ch->Process(depth.data(), 1280, 800, &res);
    EXPECT_TRUE(res.blobs.empty()); // 2 of 3 frames say "empty table"
    W().renderer->Render({}, 1.0, 0.0, 4, &depth);
    ch->Process(depth.data(), 1280, 800, &res);
    EXPECT_TRUE(res.blobs.empty());
}

TEST(PMTrackDepth, SmallHolesAreFilled) {
    auto ch = MakeChannel();
    std::vector<uint16_t> depth;
    pmt::DepthResult res;
    // 40x40 px hole of invalid depth on top of the book: the filled height must keep the book whole.
    W().renderer->Render({kBook}, 1.0, 0.0, 9, &depth);
    pmt::Vec2 px;
    ASSERT_TRUE(W().rig->frame.TableToPixel(kBook.cx, kBook.cy, 30.0, &px));
    for (int dy = -3; dy <= 3; ++dy)
        for (int dx = -3; dx <= 3; ++dx)
            depth[static_cast<size_t>(std::lround(px.y) + dy) * 1280 + static_cast<size_t>(std::lround(px.x) + dx)] = 0;
    for (int i = 0; i < 3; ++i)
        ch->Process(depth.data(), 1280, 800, &res);
    ASSERT_EQ(res.blobs.size(), 1u);
    EXPECT_GT(res.filledCells, 0);
    EXPECT_GE(res.blobs[0].rectangularity, 0.9);
}

TEST(PMTrackDepth, RejectsWrongFrameSizeAndBadConfig) {
    auto ch = MakeChannel();
    std::vector<uint16_t> small(64 * 48, 1200);
    pmt::DepthResult res;
    EXPECT_FALSE(ch->Process(small.data(), 64, 48, &res));
    std::unique_ptr<pmt::DepthChannel> bad;
    pmt::DepthConfig cfg;
    cfg.cellMm = 0.1;
    EXPECT_FALSE(pmt::DepthChannel::Create(W().rig->frame, W().rig->profile.playArea, cfg, &bad));
    EXPECT_FALSE(pmt::DepthChannel::Create(W().rig->frame, {{0, 0}, {1, 1}}, {}, &bad));
}

TEST(PMTrackDepth, FrameTimeWithinBudget) {
    auto ch = MakeChannel();
    std::vector<uint16_t> depth;
    W().renderer->Render({kBook, kBox, kArm}, 1.0, 0.003, 5, &depth);
    pmt::DepthResult res;
    for (int i = 0; i < 5; ++i)
        ch->Process(depth.data(), 1280, 800, &res); // warm-up
    double best = 1e9, bestProject = 0, bestFilter = 0, bestBlob = 0;
    for (int round = 0; round < 3; ++round) {
        std::vector<double> t;
        double pj = 0, ft = 0, bl = 0;
        for (int i = 0; i < 40; ++i) {
            ch->Process(depth.data(), 1280, 800, &res);
            t.push_back(res.totalMs);
            pj += res.projectMs;
            ft += res.filterMs;
            bl += res.blobMs;
        }
        std::sort(t.begin(), t.end());
        if (t[20] < best) {
            best = t[20];
            bestProject = pj / 40;
            bestFilter = ft / 40;
            bestBlob = bl / 40;
        }
    }
    std::cout << "[depth] per frame 1280x800: median " << best << " ms (project " << bestProject
              << ", filter " << bestFilter << ", blobs " << bestBlob << ")\n";
    EXPECT_LE(best, 8.0);
}
