// Synthetic test harness self-tests (M2-14): the IR renderer really goes through the lens model and
// the scenario builder produces consistent depth + IR + truth. These tests validate the TOOL, so the
// card channel / tracker tests can trust it.
#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <opencv2/core.hpp>
#include <opencv2/objdetect/aruco_detector.hpp>

#include "synthetic/Scenario.h"

namespace {

using pmt_test::IrBox;
using pmt_test::IrCard;
using pmt_test::IrOptions;
using pmt_test::Scenario;
using pmt_test::World;

IrOptions Clean() {
    IrOptions o;
    o.noiseSigma = 0.0;
    o.blurSigmaPx = 0.0;
    o.vignette = 0.0;
    return o;
}

uint8_t At(const std::vector<uint8_t>& im, int w, double x, double y) {
    return im[static_cast<size_t>(std::lround(y)) * static_cast<size_t>(w) + static_cast<size_t>(std::lround(x))];
}

} // namespace

// The marker corners of a rendered card appear exactly where Lens + T_cam_table project them
// (the detector is OpenCV's own, independent of PMTrack code).
TEST(PMTrackHarness, RenderedGlyphCornersLandWhereTheLensProjectsThem) {
    World& w = World::Get();
    const double poses[][3] = {{0, 0, 0}, {-600, 250, 37}, {800, -300, 200}, {-900, -400, 305}};
    for (const auto& p : poses) {
        IrCard c;
        c.glyphId = 30;
        c.cx = p[0];
        c.cy = p[1];
        c.baseZ = 0.0;
        c.thetaDeg = p[2];
        std::vector<uint8_t> img;
        w.ir->Render({c}, {}, Clean(), &img);
        cv::Mat m(w.ir->height(), w.ir->width(), CV_8UC1, img.data());
        cv::aruco::DetectorParameters prm;
        prm.cornerRefinementMethod = cv::aruco::CORNER_REFINE_SUBPIX;
        cv::aruco::ArucoDetector det(cv::aruco::getPredefinedDictionary(cv::aruco::DICT_4X4_50), prm);
        std::vector<std::vector<cv::Point2f>> corners;
        std::vector<int> ids;
        det.detectMarkers(m, corners, ids);
        ASSERT_EQ(ids.size(), 1u) << "pose " << p[0] << "," << p[1];
        EXPECT_EQ(ids[0], 30);
        const double th = p[2] * 3.14159265358979323846 / 180.0;
        // TL, TR, BR, BL of the glyph in card coordinates (right, up), at the card top plane.
        const double lx[4] = {-40, 40, 40, -40}, ly[4] = {40, 40, -40, -40};
        for (int k = 0; k < 4; ++k) {
            const double tx = p[0] + std::cos(th) * lx[k] - std::sin(th) * ly[k];
            const double ty = p[1] + std::sin(th) * lx[k] + std::cos(th) * ly[k];
            pmt::Vec2 px;
            ASSERT_TRUE(w.rig->frame.TableToPixel(tx, ty, 0.5, &px));
            // Sub-pixel agreement; the far zone is looser because the quad edges are visibly curved by the lens
            // there (about 3 mm/px, 3 px cells) and the detector fits straight edges (corner bias).
            const double tol = std::fabs(p[0]) > 700 ? 1.0 : 0.4;
            EXPECT_NEAR(corners[0][static_cast<size_t>(k)].x, px.x, tol) << "corner " << k << " pose " << p[0] << "," << p[1];
            EXPECT_NEAR(corners[0][static_cast<size_t>(k)].y, px.y, tol) << "corner " << k << " pose " << p[0] << "," << p[1];
        }
    }
}

TEST(PMTrackHarness, BoxesOcclusionAndCardOnBook) {
    World& w = World::Get();
    IrCard card;
    card.glyphId = 31;
    card.cx = 100;
    card.cy = 50;
    IrBox book;
    book.cx = 100;
    book.cy = 50;
    book.lenX = 300;
    book.lenY = 200;
    book.height = 30;
    IrBox arm;
    arm.cx = 400;
    arm.cy = 50;
    arm.lenX = 100;
    arm.lenY = 400;
    arm.height = 120;
    arm.topLevel = 125;
    std::vector<uint8_t> img;
    pmt::Vec2 px;
    // Book alone: grey top at its centre; table elsewhere.
    w.ir->Render({}, {book}, Clean(), &img);
    ASSERT_TRUE(w.rig->frame.TableToPixel(100, 50, 30, &px));
    EXPECT_EQ(At(img, w.ir->width(), px.x, px.y), book.topLevel);
    ASSERT_TRUE(w.rig->frame.TableToPixel(-500, 50, 0, &px));
    EXPECT_EQ(At(img, w.ir->width(), px.x, px.y), 85);
    // Card on the book: the tile paper shows at the book top height (quiet-zone corner of the tile).
    card.baseZ = 30.0;
    w.ir->Render({card}, {book}, Clean(), &img);
    ASSERT_TRUE(w.rig->frame.TableToPixel(100 + 45, 50 + 45, 30.5, &px)); // inside the tile, outside the glyph
    EXPECT_EQ(At(img, w.ir->width(), px.x, px.y), 215);
    // An arm in front of the card hides it (arm top level), the card beside it stays visible.
    card.baseZ = 0.0;
    card.cx = 400;
    card.cy = 50;
    w.ir->Render({card}, {arm}, Clean(), &img);
    ASSERT_TRUE(w.rig->frame.TableToPixel(400, 50, 120, &px));
    EXPECT_EQ(At(img, w.ir->width(), px.x, px.y), 125);
}

TEST(PMTrackHarness, ScenarioTruthMotionVisibilityAndCardHeight) {
    World& w = World::Get();
    Scenario s(w);
    const int book = s.AddBook(0, 0, 0);
    const int cardOn = s.AddCard(30, 20, 10, 15);
    const int cardOff = s.AddCard(31, 500, 100, 0);
    s.MoveTo(cardOff, 1.0, 2.0, 700, 100, 90);
    s.Visible(cardOff, 0.5, 2.5);
    auto t0 = s.Truth(0);
    ASSERT_EQ(t0.size(), 3u);
    EXPECT_EQ(t0[static_cast<size_t>(cardOn)].typeId, "card.ammo");
    EXPECT_EQ(t0[static_cast<size_t>(cardOn)].instance, 0);
    EXPECT_NEAR(t0[static_cast<size_t>(cardOn)].z, 30.0, 1e-9); // rests on the book
    EXPECT_NEAR(t0[static_cast<size_t>(cardOff)].z, 0.0, 1e-9);
    EXPECT_FALSE(t0[static_cast<size_t>(cardOff)].visible);
    auto t45 = s.Truth(45); // t = 1.5 s: halfway through the slide
    EXPECT_TRUE(t45[static_cast<size_t>(cardOff)].visible);
    EXPECT_NEAR(t45[static_cast<size_t>(cardOff)].x, 600.0, 1e-6);
    EXPECT_NEAR(t45[static_cast<size_t>(cardOff)].thetaDeg, 45.0, 1e-6);
    EXPECT_FALSE(s.Truth(80)[static_cast<size_t>(cardOff)].visible); // t = 2.67 s
    EXPECT_EQ(t0[static_cast<size_t>(book)].kind, pmt_test::Kind::Book);
}

TEST(PMTrackHarness, CardsAreInvisibleInDepthAndFramesAreDeterministic) {
    World& w = World::Get();
    Scenario withCard(w), without(w);
    withCard.AddCard(30, 100, 100, 10);
    without.AddCard(30, 100, 100, 10);
    without.Visible(0, 100.0); // never visible
    pmt::Frame a, b, c;
    withCard.RenderFrame(5, &a);
    without.RenderFrame(5, &b);
    withCard.RenderFrame(5, &c);
    EXPECT_EQ(a.depthMm, b.depthMm); // 0.5 mm card is below the depth resolution: not in the depth scene at all
    EXPECT_NE(a.ir, b.ir);           // ... but clearly in IR
    EXPECT_EQ(a.ir, c.ir);           // same frame index = same noise
    EXPECT_EQ(a.depthMm, c.depthMm);
    EXPECT_TRUE(a.hasDepth && a.hasIr);
    EXPECT_EQ(a.deviceTimestampUs, 166666);
}

TEST(PMTrackHarness, RenderTimeIsReported) {
    World& w = World::Get();
    Scenario s(w);
    for (int i = 0; i < 6; ++i)
        s.AddCard(25 + i, -600 + 220 * i, i % 2 ? 200 : -200, 17.0 * i);
    s.AddBook(200, 0, 20);
    pmt::Frame f;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 5; ++i)
        s.RenderFrame(i, &f);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 5.0;
    std::cout << "[harness] depth+IR render: " << ms << " ms / frame (6 cards, 1 book)\n";
    EXPECT_LT(ms, 2000.0);
}
