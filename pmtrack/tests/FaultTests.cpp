// M7-03 (service side): HealthMonitor (low depth coverage, overload degrade), the /pm/v1/status message and
// the depth-coverage ratio of the depth channel.
#include <gtest/gtest.h>

#include <cmath>

#include "PMTrack/Perception/DepthChannel.h"
#include "PMTrack/Pipeline/HealthMonitor.h"
#include "PMTrack/Pipeline/TrackerCore.h"
#include "Protocol.h"
#include "SyntheticDepth.h"

using namespace pmt;

TEST(HealthMonitorTest, LowDepthNeedsSustainedLowCoverageAndClearsWithHysteresis) {
    HealthMonitor h;
    for (int i = 0; i < 100; ++i)
        EXPECT_FALSE(h.OnDepthRatio(0.95));
    EXPECT_FALSE(h.LowDepth());
    // A short dip (a hand over the table) does not raise the flag: the EMA stays above 0.6.
    for (int i = 0; i < 5; ++i)
        h.OnDepthRatio(0.2);
    EXPECT_FALSE(h.LowDepth());
    for (int i = 0; i < 40; ++i)
        h.OnDepthRatio(0.95);
    // Sustained loss (sunlight): flag within a few dozen frames.
    bool changed = false;
    int frames = 0;
    while (!h.LowDepth() && frames < 200) {
        changed = h.OnDepthRatio(0.3) || changed;
        ++frames;
    }
    EXPECT_TRUE(h.LowDepth());
    EXPECT_TRUE(changed);
    EXPECT_LT(frames, 30);
    EXPECT_NE(h.Flags() & PMT_STATS_FLAG_LOW_DEPTH, 0);
    // Between the thresholds it stays set (hysteresis), above 0.7 it clears.
    for (int i = 0; i < 100; ++i)
        h.OnDepthRatio(0.65);
    EXPECT_TRUE(h.LowDepth());
    bool cleared = false;
    for (int i = 0; i < 100 && !cleared; ++i)
        cleared = h.OnDepthRatio(0.9);
    EXPECT_TRUE(cleared);
    EXPECT_FALSE(h.LowDepth());
}

TEST(HealthMonitorTest, TheFirstFramesCannotRaiseTheFlag) {
    HealthMonitor h;
    for (int i = 0; i < 10; ++i)
        h.OnDepthRatio(0.0); // camera just started
    EXPECT_FALSE(h.LowDepth());
}

TEST(HealthMonitorTest, OverloadDegradesCardsOnEverySecondFrameAndRecoversWithoutFlapping) {
    HealthMonitor h;
    EXPECT_TRUE(h.ShouldEvaluate(15));
    EXPECT_FALSE(h.ShouldEvaluate(14));
    EXPECT_FALSE(h.ShouldEvaluate(0));
    // Too early to trust p95.
    EXPECT_FALSE(h.EvaluateOverload(15, 100.0));
    EXPECT_FALSE(h.Overloaded());
    // Within budget.
    EXPECT_FALSE(h.EvaluateOverload(30, 20.0));
    EXPECT_FALSE(h.SkipCardsThisFrame(31));
    // Over budget: flag, cards skipped on odd frames only.
    EXPECT_TRUE(h.EvaluateOverload(45, 40.0));
    EXPECT_TRUE(h.Overloaded());
    EXPECT_NE(h.Flags() & PMT_STATS_FLAG_OVERLOAD, 0);
    int skipped = 0;
    for (int64_t f = 100; f < 200; ++f)
        if (h.SkipCardsThisFrame(f))
            ++skipped;
    EXPECT_EQ(skipped, 50);
    // Minimum dwell: a good p95 right away does not clear it.
    EXPECT_FALSE(h.EvaluateOverload(60, 10.0));
    EXPECT_TRUE(h.Overloaded());
    // After the dwell, p95 between 0.8 * budget and budget keeps it on, below 0.8 * budget clears it.
    EXPECT_FALSE(h.EvaluateOverload(300, 25.0));
    EXPECT_TRUE(h.Overloaded());
    EXPECT_TRUE(h.EvaluateOverload(315, 15.0));
    EXPECT_FALSE(h.Overloaded());
    EXPECT_FALSE(h.SkipCardsThisFrame(317));
    EXPECT_EQ(h.Flags(), 0);
}

TEST(HealthMonitorTest, OverloadCanBeDisabledForOfflineSources) {
    HealthMonitor h;
    h.SetOverloadEnabled(false);
    EXPECT_FALSE(h.EvaluateOverload(60, 500.0));
    EXPECT_FALSE(h.Overloaded());
    EXPECT_FALSE(h.SkipCardsThisFrame(61));
    h.SetOverloadEnabled(true);
    EXPECT_TRUE(h.EvaluateOverload(60, 500.0));
}

TEST(HealthMonitorTest, FlagsAreIndependentAndResettable) {
    HealthMonitor h;
    for (int i = 0; i < 60; ++i)
        h.OnDepthRatio(0.1);
    h.EvaluateOverload(60, 50.0);
    EXPECT_EQ(h.Flags(), PMT_STATS_FLAG_LOW_DEPTH | PMT_STATS_FLAG_OVERLOAD);
    h.Reset();
    EXPECT_EQ(h.Flags(), 0);
    EXPECT_FALSE(h.SkipCardsThisFrame(1));
}

TEST(StatusMessageTest, RoundTripAndStrictTypes) {
    using namespace pmt::service;
    const osc::Message m = proto::MakeStatus(PMT_STATS_FLAG_CALIB_DRIFT | PMT_STATS_FLAG_OVERLOAD);
    EXPECT_STREQ(m.address.c_str(), "/pm/v1/status");
    int32_t flags = 0;
    ASSERT_TRUE(proto::ParseStatus(m, &flags));
    EXPECT_EQ(flags, 5);
    // The wire encoding round-trips through the strict OSC codec.
    std::vector<uint8_t> bytes;
    ASSERT_TRUE(osc::Encode(m, &bytes));
    std::vector<osc::Message> back;
    ASSERT_TRUE(osc::Decode(bytes.data(), bytes.size(), osc::DecodeLimits{}, &back));
    ASSERT_EQ(back.size(), 1u);
    ASSERT_TRUE(proto::ParseStatus(back[0], &flags));
    EXPECT_EQ(flags, 5);
    // Wrong tag or address is rejected.
    osc::Message bad = m;
    bad.args[0] = osc::Arg::Float(1.0f);
    EXPECT_FALSE(proto::ParseStatus(bad, &flags));
    EXPECT_FALSE(proto::ParseStatus(proto::MakeHealth(1.0f, true), &flags));
}

namespace {
struct FaultWorld {
    std::shared_ptr<const RigContext> rig;
    std::unique_ptr<pmt_test::DepthRenderer> renderer;
    FaultWorld() {
        Result r = RigContext::Load(std::string(PMTRACK_TEST_DATA_DIR) + "/rigs/sim-pooltable-8ft.json", &rig);
        EXPECT_TRUE(r) << r.message;
        renderer = std::make_unique<pmt_test::DepthRenderer>(rig->frame);
    }
    static FaultWorld& Get() {
        static FaultWorld w;
        return w;
    }
};
} // namespace

TEST(DepthCoverageTest, EmptyTableIsFullAndBlindedImageFallsBelowTheThreshold) {
    FaultWorld& w = FaultWorld::Get();
    DepthConfig cfg;
    cfg.medianFrames = 1;
    std::unique_ptr<DepthChannel> ch;
    ASSERT_TRUE(DepthChannel::Create(w.rig->frame, w.rig->profile.playArea, cfg, &ch));
    std::vector<uint16_t> depth;
    w.renderer->Render({}, 1.0, 0.0, 1, &depth);
    DepthResult res;
    ASSERT_TRUE(ch->Process(depth.data(), w.renderer->width(), w.renderer->height(), &res));
    const double full = ch->ValidCellRatio();
    EXPECT_GT(full, 0.9);
    EXPECT_LE(full, 1.0);

    // Sunlight: the left 65 % of the image returns no depth.
    const int W = w.renderer->width(), H = w.renderer->height();
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < static_cast<int>(W * 0.65); ++x)
            depth[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)] = 0;
    ASSERT_TRUE(ch->Process(depth.data(), W, H, &res));
    const double blind = ch->ValidCellRatio();
    EXPECT_LT(blind, 0.6);
    EXPECT_LT(blind, full);

    // A flag raised in a HealthMonitor from these ratios behaves as designed.
    HealthMonitor h;
    for (int i = 0; i < 20; ++i)
        h.OnDepthRatio(full);
    EXPECT_FALSE(h.LowDepth());
    for (int i = 0; i < 40; ++i)
        h.OnDepthRatio(blind);
    EXPECT_TRUE(h.LowDepth());
}
