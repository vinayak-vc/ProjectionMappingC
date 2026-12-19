// Bench-rig additions: silhouette channel (dark objects in the IR image), generic fitter, and the depth
// channel's empty-table reference, on synthetic frames of the sim rig.
#include <gtest/gtest.h>

#include <cmath>
#include <random>

#include "PMTrack/Perception/DepthChannel.h"
#include "PMTrack/Perception/GenericFit.h"
#include "PMTrack/Perception/SilhouetteChannel.h"
#include "PMTrack/Pipeline/TrackerCore.h"
#include "SyntheticDepth.h"

namespace {

using pmt_test::DepthRenderer;
using pmt_test::SceneBox;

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

struct DarkRect {
    double x, y, thetaDeg, longMm, shortMm;
};

// IR image of a projected table: bright everywhere (projection), dark where an object lies, plus the IR dot
// pattern (sparse bright pixels) and a little noise. brightness 0 = projector off.
std::vector<uint8_t> RenderIr(const std::vector<DarkRect>& objects, int brightness = 200, uint32_t seed = 1) {
    const pmt::TableFrame& f = W().rig->frame;
    std::vector<uint8_t> img(static_cast<size_t>(f.width()) * static_cast<size_t>(f.height()));
    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> noise(-6, 6), dot(0, 99);
    for (int y = 0; y < f.height(); ++y) {
        for (int x = 0; x < f.width(); ++x) {
            int v = brightness;
            pmt::Vec2 t;
            if (f.PixelToTable({static_cast<double>(x), static_cast<double>(y)}, 0.0, &t)) {
                for (const DarkRect& o : objects) {
                    const double a = o.thetaDeg * 3.14159265358979323846 / 180.0;
                    const double dx = t.x - o.x, dy = t.y - o.y;
                    const double u = dx * std::cos(a) + dy * std::sin(a), w = -dx * std::sin(a) + dy * std::cos(a);
                    if (std::abs(u) <= o.longMm / 2 && std::abs(w) <= o.shortMm / 2)
                        v = 35;
                }
            }
            v += noise(rng);
            if (dot(rng) == 0)
                v += 60; // IR dot
            img[static_cast<size_t>(y) * static_cast<size_t>(f.width()) + static_cast<size_t>(x)] =
                static_cast<uint8_t>(std::clamp(v, 0, 255));
        }
    }
    return img;
}

std::unique_ptr<pmt::SilhouetteChannel> MakeSil(pmt::SilhouetteConfig cfg = {}) {
    std::unique_ptr<pmt::SilhouetteChannel> ch;
    pmt::Result r = pmt::SilhouetteChannel::Create(W().rig->frame, W().rig->profile.playArea, cfg, &ch);
    EXPECT_TRUE(r) << r.message;
    return ch;
}

double AngleDiff180(double a, double b) {
    double d = std::fmod(std::abs(a - b), 180.0);
    return std::min(d, 180.0 - d);
}

} // namespace

TEST(PMTrackSilhouette, FindsDarkObjectsWithPoseAndSize) {
    auto ch = MakeSil();
    const std::vector<DarkRect> objs{{200.0, -100.0, 30.0, 150.0, 75.0}, {-500.0, 250.0, 100.0, 200.0, 30.0}};
    std::vector<uint8_t> ir = RenderIr(objs);
    std::vector<pmt::ObjectCandidate> out;
    ASSERT_TRUE(ch->Process(ir.data(), W().rig->frame.width(), W().rig->frame.height(), &out));
    ASSERT_EQ(out.size(), 2u);
    for (const DarkRect& o : objs) {
        const pmt::ObjectCandidate* best = nullptr;
        for (const auto& c : out)
            if (best == nullptr || std::hypot(c.x - o.x, c.y - o.y) < std::hypot(best->x - o.x, best->y - o.y))
                best = &c;
        ASSERT_NE(best, nullptr);
        EXPECT_LT(std::hypot(best->x - o.x, best->y - o.y), 6.0);
        EXPECT_NEAR(best->longMm, o.longMm, 12.0);
        EXPECT_NEAR(best->shortMm, o.shortMm, 12.0);
        EXPECT_LT(AngleDiff180(best->thetaDeg, o.thetaDeg), 4.0);
        EXPECT_EQ(best->typeId, "object.generic");
        EXPECT_EQ(best->cls, PMT_CLASS_BOOK);
    }
    EXPECT_LT(ch->lastMs(), 200.0);
}

TEST(PMTrackSilhouette, EmptyBrightTableDarkSceneAndSpecksGiveNothing) {
    auto ch = MakeSil();
    std::vector<pmt::ObjectCandidate> out;
    const int w = W().rig->frame.width(), h = W().rig->frame.height();
    std::vector<uint8_t> empty = RenderIr({});
    ASSERT_TRUE(ch->Process(empty.data(), w, h, &out));
    EXPECT_TRUE(out.empty());
    std::vector<uint8_t> off = RenderIr({{0.0, 0.0, 0.0, 150.0, 75.0}}, 20); // projector off: nothing to judge
    ASSERT_TRUE(ch->Process(off.data(), w, h, &out));
    EXPECT_TRUE(out.empty());
    std::vector<uint8_t> speck = RenderIr({{0.0, 0.0, 0.0, 20.0, 20.0}}); // 400 mm2 < minAreaMm2
    ASSERT_TRUE(ch->Process(speck.data(), w, h, &out));
    EXPECT_TRUE(out.empty());
}

TEST(PMTrackSilhouette, RejectsWrongFrameSizeAndBadConfig) {
    auto ch = MakeSil();
    std::vector<uint8_t> ir(16 * 16, 200);
    std::vector<pmt::ObjectCandidate> out;
    EXPECT_FALSE(ch->Process(ir.data(), 16, 16, &out));
    pmt::SilhouetteConfig bad;
    bad.darkRatio = 1.5;
    std::unique_ptr<pmt::SilhouetteChannel> none;
    EXPECT_FALSE(pmt::SilhouetteChannel::Create(W().rig->frame, W().rig->profile.playArea, bad, &none));
}

TEST(PMTrackGenericFit, AcceptsSolidBlobsAndRejectsSpecksAndFlatNoise) {
    pmt::GenericFitter f;
    pmt::DepthBlob b;
    b.areaMm2 = 11000.0;
    b.maxHeightMm = 9.0;
    b.rectLongMm = 150.0;
    b.rectShortMm = 75.0;
    b.poseCenter = {10.0, 20.0};
    b.thetaDeg = 45.0;
    pmt::ObjectCandidate c;
    ASSERT_TRUE(f.Fit(b, &c));
    EXPECT_EQ(c.typeId, "object.generic");
    EXPECT_DOUBLE_EQ(c.x, 10.0);
    EXPECT_DOUBLE_EQ(c.longMm, 150.0);
    pmt::DepthBlob speck = b;
    speck.areaMm2 = 900.0;
    EXPECT_FALSE(f.Fit(speck, &c));
    pmt::DepthBlob flat = b;
    flat.maxHeightMm = 4.0;
    EXPECT_FALSE(f.Fit(flat, &c));
    bool found = true;
    (void)pmt::GenericConfig::FromCatalog(nullptr, &found);
    EXPECT_FALSE(found);
}

TEST(PMTrackDepthBackground, LearnsTheEmptyTableAndCancelsAStaticBias) {
    const int w = W().renderer->width(), h = W().renderer->height();
    // A static bias: a band of the table reads 14 mm nearer (higher) than it is.
    auto biased = [&](const std::vector<SceneBox>& scene, uint32_t seed) {
        std::vector<uint16_t> d;
        W().renderer->Render(scene, 1.0, 0.003, seed, &d);
        for (int y = h / 3; y < h / 2; ++y)
            for (int x = 0; x < w; ++x) {
                uint16_t& v = d[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
                if (v > 14)
                    v = static_cast<uint16_t>(v - 14);
            }
        return d;
    };
    pmt::DepthResult res;
    {
        std::unique_ptr<pmt::DepthChannel> plain;
        ASSERT_TRUE(pmt::DepthChannel::Create(W().rig->frame, W().rig->profile.playArea, {}, &plain));
        for (uint32_t i = 0; i < 4; ++i)
            ASSERT_TRUE(plain->Process(biased({}, i + 1).data(), w, h, &res));
        EXPECT_FALSE(res.blobs.empty()) << "the bias alone must look like an object without a reference";
    }
    pmt::DepthConfig cfg;
    cfg.backgroundFrames = 10;
    std::unique_ptr<pmt::DepthChannel> ch;
    ASSERT_TRUE(pmt::DepthChannel::Create(W().rig->frame, W().rig->profile.playArea, cfg, &ch));
    for (uint32_t i = 0; i < 10; ++i) {
        EXPECT_TRUE(ch->LearningBackground());
        ASSERT_TRUE(ch->Process(biased({}, 100 + i).data(), w, h, &res));
        EXPECT_TRUE(res.blobs.empty());
        EXPECT_GT(ch->ValidCellRatio(), 0.95); // 1.0 while learning; real coverage on the frame that completes it
    }
    EXPECT_FALSE(ch->LearningBackground());
    for (uint32_t i = 0; i < 4; ++i)
        ASSERT_TRUE(ch->Process(biased({}, 200 + i).data(), w, h, &res));
    EXPECT_TRUE(res.blobs.empty()) << "the learned reference must cancel the bias";
    const SceneBox book{-300.0, 100.0, 25.0, 210.0, 150.0, 30.0};
    for (uint32_t i = 0; i < 4; ++i)
        ASSERT_TRUE(ch->Process(biased({book}, 300 + i).data(), w, h, &res));
    ASSERT_EQ(res.blobs.size(), 1u);
    EXPECT_NEAR(res.blobs[0].poseCenter.x, -300.0, 6.0);
    EXPECT_NEAR(res.blobs[0].poseCenter.y, 100.0, 6.0);
    ch->Reset(); // a stream restart keeps the reference
    EXPECT_FALSE(ch->LearningBackground());
    ch->RelearnBackground();
    EXPECT_TRUE(ch->LearningBackground());
}

TEST(PMTrackSilhouette, LightPartsDoNotSplitAnObject) {
    // A spirit level: two dark halves with a 10 mm light vial between them, plus a separate object 60 mm away.
    auto ch = MakeSil();
    std::vector<uint8_t> ir = RenderIr({{-55.0, 0.0, 0.0, 100.0, 35.0}, {55.0, 0.0, 0.0, 100.0, 35.0},
                                        {0.0, 120.0, 0.0, 120.0, 50.0}});
    std::vector<pmt::ObjectCandidate> out;
    ASSERT_TRUE(ch->Process(ir.data(), W().rig->frame.width(), W().rig->frame.height(), &out));
    ASSERT_EQ(out.size(), 2u);
    const pmt::ObjectCandidate& level = std::abs(out[0].y) < std::abs(out[1].y) ? out[0] : out[1];
    EXPECT_NEAR(level.x, 0.0, 6.0);
    EXPECT_NEAR(level.longMm, 210.0, 12.0);
}
