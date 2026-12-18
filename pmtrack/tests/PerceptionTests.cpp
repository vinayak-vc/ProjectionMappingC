// Depth channel (M2-04), arm filter (M2-05), book fit (M2-06) on synthetic depth frames of the sim rig.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <thread>

#include "PMTrack/C_API/TrackerAPI.h"
#include "PMTrack/Perception/DepthChannel.h"
#include "PMTrack/Pipeline/TrackerCore.h"
#include "PMTrack/Record/Session.h"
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
    // The card budget is 8 ms (measured 4.3 ms on an idle machine, see the line above). The assertion
    // leaves 2x headroom because ctest runs tests in parallel and a loaded CI box would flake.
    EXPECT_LE(best, 16.0);
}

// ------------------------------------------------------------------------------------ arm filter (M2-05)

namespace {
pmt::DepthBlob MakeBlob(int id, double areaMm2, double maxH, bool border) {
    pmt::DepthBlob b;
    b.id = id;
    b.areaMm2 = areaMm2;
    b.maxHeightMm = maxH;
    b.meanHeightMm = maxH;
    b.touchesBorder = border;
    b.centroid = {100.0 * id, 0};
    b.bboxMin = {100.0 * id - 50, -50};
    b.bboxMax = {100.0 * id + 50, 50};
    b.hull = {{100.0 * id - 50, -50}, {100.0 * id + 50, -50}, {100.0 * id + 50, 50}, {100.0 * id - 50, 50}};
    return b;
}
} // namespace

TEST(PMTrackArmFilter, RulesAreIndependentAndCombine) {
    const std::vector<pmt::DepthBlob> blobs = {
        MakeBlob(0, 30000, 30, false),   // plain object
        MakeBlob(1, 30000, 30, true),    // touches the border
        MakeBlob(2, 30000, 300, false),  // too tall
        MakeBlob(3, 200000, 30, false),  // too large
        MakeBlob(4, 200000, 400, true),  // all three
    };
    const pmt::ArmClassification c = pmt::ClassifyArms(blobs, {});
    ASSERT_EQ(c.objectBlobIndex.size(), 1u);
    EXPECT_EQ(c.objectBlobIndex[0], 0u);
    ASSERT_EQ(c.zones.size(), 4u);
    EXPECT_EQ(c.zones[0].reasons, pmt::kArmTouchesBorder);
    EXPECT_EQ(c.zones[1].reasons, pmt::kArmTooTall);
    EXPECT_EQ(c.zones[2].reasons, pmt::kArmTooLarge);
    EXPECT_EQ(c.zones[3].reasons, pmt::kArmTouchesBorder | pmt::kArmTooTall | pmt::kArmTooLarge);
    EXPECT_EQ(c.zones[0].blobId, 1);
    // Thresholds are configurable.
    pmt::ArmConfig cfg;
    cfg.maxObjectHeightMm = 400.0;
    cfg.maxObjectAreaMm2 = 300000.0;
    EXPECT_EQ(pmt::ClassifyArms(blobs, cfg).objectBlobIndex.size(), 3u); // 0, 2, 3 are objects now
}

TEST(PMTrackArmFilter, ZoneContainsWithMargin) {
    const pmt::DepthBlob b = MakeBlob(1, 1000, 100, true);
    const pmt::ArmClassification c = pmt::ClassifyArms({b}, {});
    ASSERT_EQ(c.zones.size(), 1u);
    const pmt::OcclusionZone& z = c.zones[0];
    EXPECT_TRUE(z.Contains({100, 0}));
    EXPECT_TRUE(z.Contains({149, 49}));
    EXPECT_FALSE(z.Contains({160, 0}));
    EXPECT_TRUE(z.Contains({160, 0}, 20.0)); // margin grows the zone
    EXPECT_FALSE(z.Contains({100, 200}, 20.0));
}

TEST(PMTrackArmFilter, ArmEnteringFromBorderIsNeverAnObject) {
    std::unique_ptr<pmt::DepthPerception> dp;
    ASSERT_TRUE(pmt::DepthPerception::Create(W().rig->frame, W().rig->profile.playArea, nullptr, {}, &dp));
    std::vector<uint16_t> depth;
    pmt::PerceptionFrame pf;
    // Arm reaching from the near long rail toward the book, with and without the book on the table.
    const SceneBox reach{kBook.cx, -500.0, 90.0, 900.0, 90.0, 120.0};
    for (const std::vector<SceneBox>& scene :
         {std::vector<SceneBox>{kArm}, std::vector<SceneBox>{kBook, kBox, kArm},
          std::vector<SceneBox>{kBook, reach}}) {
        dp->Reset();
        for (int i = 0; i < 4; ++i) {
            W().renderer->Render(scene, 1.0, 0.003, 30 + static_cast<uint32_t>(i), &depth);
            ASSERT_TRUE(dp->Process(depth.data(), 1280, 800, &pf));
        }
        ASSERT_GE(pf.zones.size(), 1u);
        bool armZone = false;
        for (const pmt::OcclusionZone& z : pf.zones) {
            EXPECT_TRUE(z.reasons & pmt::kArmTouchesBorder);
            armZone |= z.Contains({kArm.cx, -300.0}) || z.Contains({reach.cx, -300.0});
        }
        EXPECT_TRUE(armZone);
        // No candidate may come from the arm: every candidate is the book or the box.
        for (const pmt::ObjectCandidate& c : pf.candidates) {
            const bool isBook = std::hypot(c.x - kBook.cx, c.y - kBook.cy) < 10.0;
            const bool isBox = std::hypot(c.x - kBox.cx, c.y - kBox.cy) < 10.0;
            EXPECT_TRUE(isBook || isBox) << c.x << "," << c.y;
        }
    }
}

TEST(PMTrackArmFilter, TallAndHugeObjectsAreOcclusionNotObjects) {
    std::unique_ptr<pmt::DepthPerception> dp;
    ASSERT_TRUE(pmt::DepthPerception::Create(W().rig->frame, W().rig->profile.playArea, nullptr, {}, &dp));
    std::vector<uint16_t> depth;
    pmt::PerceptionFrame pf;
    // A 300 mm tall block in the middle (a raised hand) and a 450 x 400 mm sheet, neither at a border.
    const SceneBox tall{0.0, 0.0, 0.0, 80.0, 80.0, 300.0};
    const SceneBox sheet{-600.0, 100.0, 0.0, 450.0, 400.0, 30.0};
    for (int i = 0; i < 4; ++i) {
        W().renderer->Render({tall, sheet}, 1.0, 0.003, 50 + static_cast<uint32_t>(i), &depth);
        ASSERT_TRUE(dp->Process(depth.data(), 1280, 800, &pf));
    }
    EXPECT_EQ(pf.candidates.size(), 0u);
    ASSERT_EQ(pf.zones.size(), 2u);
    uint32_t all = 0;
    for (const auto& z : pf.zones)
        all |= z.reasons;
    EXPECT_TRUE(all & pmt::kArmTooTall);
    EXPECT_TRUE(all & pmt::kArmTooLarge);
}

// ------------------------------------------------------------------------------------ book fit (M2-06)

namespace {
pmt::DepthBlob GoodBook() {
    pmt::DepthBlob b;
    b.id = 3;
    b.areaMm2 = 31000;
    b.rectangularity = 0.95;
    b.heightStdMm = 0.5;
    b.meanHeightMm = 30;
    b.maxHeightMm = 32;
    b.poseCenter = {120.5, -80.25};
    b.poseLongMm = 208;
    b.poseShortMm = 148;
    b.thetaDeg = 25.5;
    return b;
}
} // namespace

TEST(PMTrackBookFit, AcceptsAGoodBookAndRejectsEachViolation) {
    const pmt::BookFitter fit;
    pmt::ObjectCandidate c;
    ASSERT_TRUE(fit.Fit(GoodBook(), &c));
    EXPECT_EQ(c.cls, PMT_CLASS_BOOK);
    EXPECT_EQ(c.typeId, "book.generic");
    EXPECT_DOUBLE_EQ(c.x, 120.5);
    EXPECT_DOUBLE_EQ(c.y, -80.25);
    EXPECT_DOUBLE_EQ(c.thetaDeg, 25.5);
    EXPECT_EQ(c.blobId, 3);
    EXPECT_GT(c.confidence, 0.5);

    auto reject = [&](auto mutate) {
        pmt::DepthBlob b = GoodBook();
        mutate(b);
        pmt::ObjectCandidate k;
        return !fit.Fit(b, &k);
    };
    EXPECT_TRUE(reject([](pmt::DepthBlob& b) { b.rectangularity = 0.85; }));
    EXPECT_TRUE(reject([](pmt::DepthBlob& b) { b.heightStdMm = 4.5; }));
    EXPECT_TRUE(reject([](pmt::DepthBlob& b) { b.meanHeightMm = 10; }));
    EXPECT_TRUE(reject([](pmt::DepthBlob& b) { b.meanHeightMm = 70; }));
    EXPECT_TRUE(reject([](pmt::DepthBlob& b) { b.poseLongMm = 400; }));
    EXPECT_TRUE(reject([](pmt::DepthBlob& b) { b.poseLongMm = 60; b.poseShortMm = 50; }));
    EXPECT_TRUE(reject([](pmt::DepthBlob& b) { b.poseShortMm = 40; }));
}

TEST(PMTrackBookFit, TakesRangesFromTheCatalogue) {
    pmt::Catalog cat;
    ASSERT_TRUE(pmt::Catalog::LoadDir(std::string(PMTRACK_TEST_DATA_DIR) + "/catalog_v1", &cat));
    const pmt::BookConfig cfg = pmt::BookConfig::FromCatalog(&cat);
    EXPECT_DOUBLE_EQ(cfg.minHeightMm, 15.0);
    EXPECT_DOUBLE_EQ(cfg.maxHeightMm, 60.0);
    EXPECT_DOUBLE_EQ(cfg.minLongMm, 120.0);
    EXPECT_DOUBLE_EQ(cfg.minShortMm, 90.0);
    EXPECT_DOUBLE_EQ(cfg.maxLongMm, 320.0);
    EXPECT_DOUBLE_EQ(cfg.maxShortMm, 240.0);
    const pmt::BookConfig dflt = pmt::BookConfig::FromCatalog(nullptr);
    EXPECT_DOUBLE_EQ(dflt.maxLongMm, 320.0);
}

TEST(PMTrackBookFit, BookAndBoxThroughTheWholeDepthPath) {
    std::unique_ptr<pmt::DepthPerception> dp;
    ASSERT_TRUE(pmt::DepthPerception::Create(W().rig->frame, W().rig->profile.playArea, nullptr, {}, &dp));
    std::vector<uint16_t> depth;
    pmt::PerceptionFrame pf;
    for (int i = 0; i < 4; ++i) {
        W().renderer->Render({kBook, kBox}, 1.0, 0.003, 70 + static_cast<uint32_t>(i), &depth);
        ASSERT_TRUE(dp->Process(depth.data(), 1280, 800, &pf));
    }
    // The 60 x 60 x 40 mm box is too small for a book: it stays unclassified (future mold matching).
    ASSERT_EQ(pf.candidates.size(), 1u);
    EXPECT_EQ(pf.unclassified.size(), 1u);
    const pmt::ObjectCandidate& c = pf.candidates[0];
    EXPECT_LE(std::hypot(c.x - kBook.cx, c.y - kBook.cy), 2.0);
    EXPECT_LE(AngleDiff180(c.thetaDeg, kBook.thetaDeg), 1.0);
    EXPECT_NEAR(c.heightMm, 30.0, 2.0);
}

// ------------------------------------------------------------------------------------ extension point

namespace {
class BoxFitter final : public pmt::IObjectFitter {
public:
    bool Fit(const pmt::DepthBlob& b, pmt::ObjectCandidate* out) const override {
        if (b.areaMm2 > 8000.0)
            return false;
        out->cls = PMT_CLASS_MOLD;
        out->typeId = "mold.test";
        out->x = b.poseCenter.x;
        out->y = b.poseCenter.y;
        out->heightMm = b.meanHeightMm;
        out->confidence = 0.9;
        out->blobId = b.id;
        return true;
    }
};
} // namespace

TEST(PMTrackBookFit, AdditionalFittersPlugIn) {
    std::unique_ptr<pmt::DepthPerception> dp;
    ASSERT_TRUE(pmt::DepthPerception::Create(W().rig->frame, W().rig->profile.playArea, nullptr, {}, &dp));
    dp->AddFitter(std::make_unique<BoxFitter>());
    std::vector<uint16_t> depth;
    pmt::PerceptionFrame pf;
    for (int i = 0; i < 4; ++i) {
        W().renderer->Render({kBook, kBox}, 1.0, 0.003, 90 + static_cast<uint32_t>(i), &depth);
        ASSERT_TRUE(dp->Process(depth.data(), 1280, 800, &pf));
    }
    ASSERT_EQ(pf.candidates.size(), 2u);
    EXPECT_EQ(pf.unclassified.size(), 0u);
    int books = 0, molds = 0;
    for (const auto& c : pf.candidates) {
        books += c.cls == PMT_CLASS_BOOK;
        molds += c.cls == PMT_CLASS_MOLD;
    }
    EXPECT_EQ(books, 1);
    EXPECT_EQ(molds, 1);
}

// ------------------------------------------------------------------------------------ end to end

namespace {

constexpr bool kDebugE2E = false; // set true to dump every snapshot of the end-to-end test

struct Truth {
    bool book = true, box = true, arm = false;
    SceneBox armBox;
};

std::string MakeSyntheticSession(const std::string& dir, const std::vector<Truth>& frames, double fps = 30.0) {
    pmt::SessionStream st;
    st.name = "depth";
    st.socket = "CAM_B";
    st.width = 1280;
    st.height = 800;
    st.format = pmt::PixelFormat::DepthU16Mm;
    pmt::SessionWriter w;
    EXPECT_TRUE(w.Open(dir, {st}, "", 1));
    std::vector<uint16_t> depth;
    const int64_t period = static_cast<int64_t>(1e6 / fps);
    for (size_t i = 0; i < frames.size(); ++i) {
        std::vector<SceneBox> scene;
        if (frames[i].book)
            scene.push_back(kBook);
        if (frames[i].box)
            scene.push_back(kBox);
        if (frames[i].arm)
            scene.push_back(frames[i].armBox);
        W().renderer->Render(scene, 1.0, 0.003, 1000 + static_cast<uint32_t>(i), &depth);
        EXPECT_TRUE(w.WriteFrame(0, static_cast<int64_t>(i), static_cast<int64_t>(i) * period, 0, 0,
                            reinterpret_cast<const uint8_t*>(depth.data()), depth.size() * 2));
    }
    EXPECT_TRUE(w.Close());
    return dir;
}

} // namespace

TEST(PMTrackEndToEnd, ArmSweepsOverBookThroughReplayedSession) {
    // Frames: 0-19 book+box, 20-34 an arm lies across the book, 35-54 the arm is gone again.
    const SceneBox over{kBook.cx, -300.0, 90.0, 900.0, 90.0, 120.0};
    std::vector<Truth> frames(55);
    for (size_t i = 20; i < 35; ++i) {
        frames[i].arm = true;
        frames[i].armBox = over;
    }
    const auto dirPath = std::filesystem::temp_directory_path() /
                         ("pmtrack_e2e_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const std::string dir = dirPath.string();
    MakeSyntheticSession(dir, frames);

    pmt_config_t cfg;
    pmt_config_default(&cfg);
    std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "%s?fast", dir.c_str());
    std::snprintf(cfg.rigProfilePath, sizeof cfg.rigProfilePath, "%s/rigs/sim-pooltable-8ft.json", PMTRACK_TEST_DATA_DIR);
    std::snprintf(cfg.cataloguePath, sizeof cfg.cataloguePath, "%s/catalog_v1", PMTRACK_TEST_DATA_DIR);
    pmt::TrackerCore core(cfg);
    pmt_status_t st = PMT_OK;
    ASSERT_TRUE(core.Init(&st));
    struct Snap {
        std::vector<pmt_object_t> objs;
        size_t zones = 0;
    };
    std::vector<Snap> snaps;
    core.SetSnapshotObserver([&](int64_t, int64_t, const pmt_object_t* o, int32_t n) {
        Snap s;
        s.objs.assign(o, o + n);
        const auto sum = core.LastPerception();
        s.zones = sum.zones.size();
        if (kDebugE2E) {
            std::cout << "snap " << snaps.size() << " objs " << n << " zones " << s.zones << " blobs " << sum.blobCount
                      << " cand " << sum.candidateCount;
            for (int i = 0; i < n; ++i)
                std::cout << " [id " << o[i].trackId << " st " << o[i].state << " x " << o[i].x_mm << " y " << o[i].y_mm << "]";
            for (const auto& b : sum.blobs)
                std::cout << " {blob c(" << b.poseCenter.x << "," << b.poseCenter.y << ") A " << b.areaMm2 << " rect " << b.rectangularity
                          << " std " << b.heightStdMm << " h " << b.meanHeightMm << " border " << b.touchesBorder << "}";
            std::cout << "\n";
        }
        snaps.push_back(std::move(s));
    });
    ASSERT_TRUE(core.Start(&st));
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (core.Stats().deviceState != 2 && std::chrono::steady_clock::now() < end)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    core.Stop();
    std::error_code ec;
    std::filesystem::remove_all(dirPath, ec);
    ASSERT_EQ(snaps.size(), frames.size());

    // Whole run: never more than the one book, and never an object anywhere but on the book (0 false
    // objects from the arm, the box is too small for a book).
    for (const Snap& sn : snaps) {
        ASSERT_LE(sn.objs.size(), 1u);
        for (const pmt_object_t& o : sn.objs) {
            EXPECT_LE(std::hypot(o.x_mm - kBook.cx, o.y_mm - kBook.cy), 8.0);
            EXPECT_EQ(o.cls, PMT_CLASS_BOOK);
            EXPECT_STREQ(o.typeId, "book.generic");
        }
    }
    // End of the first phase: the book is placed.
    ASSERT_EQ(snaps[19].objs.size(), 1u);
    const pmt_object_t book = snaps[19].objs[0];
    EXPECT_EQ(book.state, PMT_STATE_PLACED);
    EXPECT_EQ(snaps[19].zones, 0u);
    EXPECT_LE(std::hypot(book.x_mm - kBook.cx, book.y_mm - kBook.cy), 2.0);
    EXPECT_LE(AngleDiff180(book.theta_deg, kBook.thetaDeg), 1.0);
    // Arm over it: occlusion zone present, the book is held (same id, same pose) as OCCLUDED.
    for (size_t k = 24; k < 35; ++k) {
        ASSERT_EQ(snaps[k].objs.size(), 1u) << "frame " << k;
        EXPECT_EQ(snaps[k].objs[0].trackId, book.trackId);
        EXPECT_EQ(snaps[k].objs[0].state, PMT_STATE_OCCLUDED) << "frame " << k;
        EXPECT_FLOAT_EQ(snaps[k].objs[0].x_mm, snaps[24].objs[0].x_mm); // held pose does not drift
        EXPECT_LE(std::hypot(snaps[k].objs[0].x_mm - kBook.cx, snaps[k].objs[0].y_mm - kBook.cy), 2.0);
        EXPECT_GE(snaps[k].zones, 1u);
    }
    // Arm gone: same track back, placed again, pose as before.
    ASSERT_EQ(snaps[54].objs.size(), 1u);
    EXPECT_EQ(snaps[54].objs[0].trackId, book.trackId);
    EXPECT_EQ(snaps[54].objs[0].state, PMT_STATE_PLACED);
    EXPECT_EQ(snaps[54].zones, 0u);
    EXPECT_LE(std::hypot(snaps[54].objs[0].x_mm - kBook.cx, snaps[54].objs[0].y_mm - kBook.cy), 2.0);
    EXPECT_LE(AngleDiff180(snaps[54].objs[0].theta_deg, kBook.thetaDeg), 1.0);
}

TEST(PMTrackEndToEnd, ReplayIsDeterministicWithRealPerception) {
    // Same session, two replays: identical snapshot sequences (object bytes included).
    std::vector<Truth> frames(24);
    const auto dirPath = std::filesystem::temp_directory_path() /
                         ("pmtrack_e2edet_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    MakeSyntheticSession(dirPath.string(), frames);
    auto run = [&] {
        std::vector<std::string> log;
        pmt_config_t cfg;
        pmt_config_default(&cfg);
        std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "%s?fast", dirPath.string().c_str());
        std::snprintf(cfg.rigProfilePath, sizeof cfg.rigProfilePath, "%s/rigs/sim-pooltable-8ft.json", PMTRACK_TEST_DATA_DIR);
        pmt::TrackerCore core(cfg);
        pmt_status_t st = PMT_OK;
        EXPECT_TRUE(core.Init(&st));
        core.SetSnapshotObserver([&](int64_t seq, int64_t ts, const pmt_object_t* o, int32_t n) {
            std::string s = std::to_string(seq) + "/" + std::to_string(ts) + "/" + std::to_string(n) + ":";
            s.append(reinterpret_cast<const char*>(o), sizeof(pmt_object_t) * static_cast<size_t>(n));
            log.push_back(std::move(s));
        });
        EXPECT_TRUE(core.Start(&st));
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (core.Stats().deviceState != 2 && std::chrono::steady_clock::now() < end)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        core.Stop();
        return log;
    };
    const auto a = run(), b = run();
    std::error_code ec;
    std::filesystem::remove_all(dirPath, ec);
    ASSERT_EQ(a.size(), 24u);
    EXPECT_EQ(a, b);
    EXPECT_NE(a.back().back(), ':'); // there are objects (the last snapshot carries payload bytes)
}

// Manual helper (not run by default): writes the arm-sweep scene as a session folder to the path in the
// environment variable PMTRACK_DEMO_SESSION_DIR, to look at it with pmtrack_replay --out <dir>:
//   pmtrack_tests --gtest_also_run_disabled_tests --gtest_filter=*WriteDemoSession
TEST(PMTrackEndToEnd, DISABLED_WriteDemoSession) {
    char* dir = nullptr;
    size_t len = 0;
    ASSERT_EQ(_dupenv_s(&dir, &len, "PMTRACK_DEMO_SESSION_DIR"), 0);
    ASSERT_NE(dir, nullptr) << "set PMTRACK_DEMO_SESSION_DIR";
    const std::string out = dir;
    free(dir);
    const SceneBox over{kBook.cx, -300.0, 90.0, 900.0, 90.0, 120.0};
    std::vector<Truth> frames(90);
    for (size_t i = 30; i < 60; ++i) {
        frames[i].arm = true;
        frames[i].armBox = over;
    }
    MakeSyntheticSession(out, frames);
}
