// M2-01: OakFrameSource logic (plugin ABI, watchdog, reconnect, drops) against a fake device.
// No camera and no DepthAI: the real device lives in the PMTrackOak plugin (pmtrack/oak).
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

#include "PMTrack/C_API/TrackerAPI.h"
#include "PMTrack/Device/OakFrameSource.h"

using namespace pmt;

namespace {

constexpr int32_t kW = 16, kH = 8;

// Behaviour switches of the fake device (one device at a time, which is all the tests need).
struct Fake {
    static inline std::atomic<int> mode{0};      // 0 deliver frames, 1 stall (timeouts), 2 report LOST
    static inline std::atomic<int> openFails{0}; // number of upcoming open() calls that fail
    static inline std::atomic<int> opens{0}, closes{0};
    static inline std::atomic<int64_t> seq{0};
    static inline std::atomic<int64_t> seqJump{0}; // added to the next frame's sequence number
    static inline std::atomic<int> abi{PMT_OAK_ABI_VERSION};
    static inline char lastErr[64] = "fake error";

    static void Reset() {
        mode = 0;
        openFails = 0;
        opens = 0;
        closes = 0;
        seq = 0;
        seqJump = 0;
        abi = PMT_OAK_ABI_VERSION;
    }

    static int32_t Abi() { return abi.load(); }
    static int32_t Open(const pmt_oak_open_t* cfg, void** handle, int32_t* w, int32_t* h, char* err,
                        int32_t errCap) {
        if (cfg == nullptr || cfg->structSize != static_cast<int32_t>(sizeof(pmt_oak_open_t)))
            return 1;
        if (openFails.load() > 0) {
            openFails.fetch_sub(1);
            std::snprintf(err, static_cast<size_t>(errCap), "no available devices");
            return 2;
        }
        ++opens;
        *handle = &opens; // any non-null token
        *w = kW;
        *h = kH;
        return 0;
    }
    static int32_t Read(void*, uint16_t* depth, uint8_t* ir, int32_t* hasIr, int64_t* devTs,
                        int64_t* hostTs, int64_t* sq, int32_t timeoutMs) {
        const int m = mode.load();
        if (m == 2)
            return PMT_OAK_LOST;
        if (m == 1) {
            std::this_thread::sleep_for(std::chrono::milliseconds(timeoutMs));
            return PMT_OAK_TIMEOUT;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
        const int64_t s = seq.fetch_add(1 + seqJump.exchange(0)) + 1 + 0;
        for (int32_t i = 0; i < kW * kH; ++i) {
            depth[i] = static_cast<uint16_t>(1000 + (s % 100));
            ir[i] = 7;
        }
        *hasIr = 1;
        *devTs = s * 33333;
        *hostTs = SteadyNowUs();
        *sq = s;
        return PMT_OAK_FRAME;
    }
    static const char* LastError(void*) { return lastErr; }
    static void Close(void*) { ++closes; }

    static OakFrameSource::ApiLoader Loader() {
        return [](const std::string&, pmt_oak_api_t* api) {
            api->abi_version = &Fake::Abi;
            api->open = &Fake::Open;
            api->read = &Fake::Read;
            api->last_error = &Fake::LastError;
            api->close = &Fake::Close;
            return Result::Ok();
        };
    }
};

OakOptions FastOptions() {
    OakOptions o;
    o.watchdogMs = 200;
    o.backoffStartMs = 30;
    o.backoffMaxMs = 100;
    return o;
}

class OakFrameSourceTest : public ::testing::Test {
protected:
    void SetUp() override { Fake::Reset(); }
};

} // namespace

TEST(OakOptionsTest, DefaultsAndOverrides) {
    OakOptions o;
    ASSERT_TRUE(OakOptions::Parse("", &o));
    EXPECT_EQ(o.fps, 30);
    EXPECT_EQ(o.exposureUs, 8000);
    EXPECT_EQ(o.mainsHz, 50);
    EXPECT_EQ(o.median, 0);
    EXPECT_EQ(o.lrCheck, 1);
    EXPECT_EQ(o.postFilters, 0);
    EXPECT_EQ(o.dotIntensity, 0.0f);
    ASSERT_TRUE(OakOptions::Parse("oak:fps=60,exp=0,iso=800,dot=0.75,flood=0.2,mains=60,retries=3,plugin=x.dll", &o));
    EXPECT_EQ(o.fps, 60);
    EXPECT_EQ(o.exposureUs, 0);
    EXPECT_EQ(o.iso, 800);
    EXPECT_FLOAT_EQ(o.dotIntensity, 0.75f);
    EXPECT_FLOAT_EQ(o.floodIntensity, 0.2f);
    EXPECT_EQ(o.mainsHz, 60);
    EXPECT_EQ(o.retries, 3);
    EXPECT_EQ(o.plugin, "x.dll");
}

TEST(OakOptionsTest, RejectsBadInput) {
    OakOptions o;
    EXPECT_FALSE(OakOptions::Parse("oak:fps=0", &o));
    EXPECT_FALSE(OakOptions::Parse("oak:fps=abc", &o));
    EXPECT_FALSE(OakOptions::Parse("oak:mains=55", &o));
    EXPECT_FALSE(OakOptions::Parse("oak:median=4", &o));
    EXPECT_FALSE(OakOptions::Parse("oak:post=2", &o));
    ASSERT_TRUE(OakOptions::Parse("oak:post=1,lrcheck=0,median=5", &o));
    EXPECT_EQ(o.postFilters, 1);
    EXPECT_EQ(o.lrCheck, 0);
    EXPECT_EQ(o.median, 5);
    EXPECT_FALSE(OakOptions::Parse("oak:bogus=1", &o));
    EXPECT_FALSE(OakOptions::Parse("oak:fps", &o));
    EXPECT_FALSE(OakOptions::Parse("oak:dot=-1", &o));
    EXPECT_FALSE(OakOptions::Parse("oak:flood=1.5", &o));
    EXPECT_FALSE(OakOptions::Parse("replay:foo", &o));
}

TEST_F(OakFrameSourceTest, DeliversFramesWithSequenceAndTimestamps) {
    OakFrameSource src(FastOptions(), Fake::Loader());
    ASSERT_TRUE(src.Open());
    EXPECT_EQ(src.Width(), kW);
    EXPECT_EQ(src.Height(), kH);
    Frame f;
    f.Allocate(kW, kH);
    int64_t prevDev = 0;
    for (int i = 1; i <= 5; ++i) {
        ASSERT_TRUE(src.Read(f));
        EXPECT_EQ(f.seq, i);
        EXPECT_TRUE(f.hasDepth);
        EXPECT_TRUE(f.hasIr);
        EXPECT_EQ(f.width, kW);
        EXPECT_GT(f.deviceTimestampUs, prevDev);
        EXPECT_GT(f.hostTimestampUs, 0);
        EXPECT_EQ(f.depthMm[0], static_cast<uint16_t>(1000 + (i % 100)));
        EXPECT_EQ(f.ir[5], 7);
        prevDev = f.deviceTimestampUs;
    }
    EXPECT_EQ(src.deviceDrops(), 0);
    EXPECT_FALSE(src.Failed());
    src.Close();
    EXPECT_FALSE(src.Read(f));
}

TEST_F(OakFrameSourceTest, CountsFramesLostOnTheDevice) {
    OakFrameSource src(FastOptions(), Fake::Loader());
    ASSERT_TRUE(src.Open());
    Frame f;
    f.Allocate(kW, kH);
    ASSERT_TRUE(src.Read(f));
    Fake::seqJump = 4; // the device skipped 4 sequence numbers
    ASSERT_TRUE(src.Read(f));
    ASSERT_TRUE(src.Read(f));
    EXPECT_EQ(src.deviceDrops(), 4);
    EXPECT_EQ(f.seq, 3); // the host sequence is gap-free
}

TEST_F(OakFrameSourceTest, WatchdogDeclaresLossThenReconnects) {
    OakFrameSource src(FastOptions(), Fake::Loader());
    std::atomic<int> lostEvents{0}, backEvents{0};
    src.SetLinkListener([&](bool lost) {
        if (lost) {
            ++lostEvents;
            Fake::mode = 0; // the camera is plugged back in right after the loss is declared
        } else {
            ++backEvents;
        }
    });
    ASSERT_TRUE(src.Open());
    Frame f;
    f.Allocate(kW, kH);
    ASSERT_TRUE(src.Read(f));
    Fake::mode = 1; // frames stop (USB stall)
    const auto t0 = std::chrono::steady_clock::now();
    ASSERT_TRUE(src.Read(f)); // returns only after loss + reconnect
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_GE(ms, 190); // watchdog of 200 ms was honoured
    EXPECT_LT(ms, 1500);
    EXPECT_EQ(lostEvents.load(), 1);
    EXPECT_EQ(backEvents.load(), 1);
    EXPECT_EQ(src.reconnects(), 1);
    EXPECT_EQ(Fake::opens.load(), 2);
    EXPECT_EQ(Fake::closes.load(), 1);
    EXPECT_EQ(f.seq, 2); // sequence continues across the reconnect
    EXPECT_FALSE(src.Failed());
}

TEST_F(OakFrameSourceTest, ExplicitLostIsHandledWithoutWaitingForTheWatchdog) {
    OakOptions o = FastOptions();
    o.watchdogMs = 5000;
    OakFrameSource src(o, Fake::Loader());
    src.SetLinkListener([](bool lost) {
        if (lost)
            Fake::mode = 0;
    });
    ASSERT_TRUE(src.Open());
    Frame f;
    f.Allocate(kW, kH);
    ASSERT_TRUE(src.Read(f));
    Fake::mode = 2;
    const auto t0 = std::chrono::steady_clock::now();
    ASSERT_TRUE(src.Read(f));
    EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count(), 1000);
    EXPECT_EQ(src.reconnects(), 1);
}

TEST_F(OakFrameSourceTest, ReconnectRetriesWithBackoffUntilTheDeviceReturns) {
    OakFrameSource src(FastOptions(), Fake::Loader());
    src.SetLinkListener([](bool lost) {
        if (lost) {
            Fake::mode = 0;
            Fake::openFails = 3; // unplugged: the next three opens fail
        }
    });
    ASSERT_TRUE(src.Open());
    Frame f;
    f.Allocate(kW, kH);
    ASSERT_TRUE(src.Read(f));
    Fake::mode = 2;
    ASSERT_TRUE(src.Read(f));
    EXPECT_EQ(Fake::openFails.load(), 0);
    EXPECT_EQ(src.reconnects(), 1);
    EXPECT_FALSE(src.Failed());
}

TEST_F(OakFrameSourceTest, GivesUpAfterTheRetryLimit) {
    OakOptions o = FastOptions();
    o.retries = 2;
    OakFrameSource src(o, Fake::Loader());
    src.SetLinkListener([](bool lost) {
        if (lost)
            Fake::openFails = 1000;
    });
    ASSERT_TRUE(src.Open());
    Frame f;
    f.Allocate(kW, kH);
    ASSERT_TRUE(src.Read(f));
    Fake::mode = 2;
    EXPECT_FALSE(src.Read(f));
    EXPECT_TRUE(src.Failed());
}

TEST_F(OakFrameSourceTest, CloseUnblocksAReadThatIsWaitingToReconnect) {
    OakOptions o = FastOptions();
    o.backoffStartMs = 5000;
    o.backoffMaxMs = 5000;
    OakFrameSource src(o, Fake::Loader());
    std::atomic<bool> sawLost{false};
    src.SetLinkListener([&](bool lost) {
        if (lost)
            sawLost = true;
    });
    ASSERT_TRUE(src.Open());
    Frame f;
    f.Allocate(kW, kH);
    ASSERT_TRUE(src.Read(f));
    Fake::mode = 2;
    std::atomic<bool> readReturned{false}, readResult{true};
    std::thread reader([&] {
        readResult = src.Read(f);
        readReturned = true;
    });
    while (!sawLost.load())
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::this_thread::sleep_for(std::chrono::milliseconds(100)); // now inside the 5 s backoff
    EXPECT_FALSE(readReturned.load());
    const auto t0 = std::chrono::steady_clock::now();
    src.Close();
    reader.join();
    EXPECT_FALSE(readResult.load());
    EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count(), 500);
    EXPECT_FALSE(src.Failed()); // closed by the caller, not a failure
}

TEST_F(OakFrameSourceTest, OpenFailureCarriesTheDeviceMessage) {
    Fake::openFails = 1;
    OakFrameSource src(FastOptions(), Fake::Loader());
    Result r = src.Open();
    EXPECT_FALSE(r);
    EXPECT_NE(r.message.find("no available devices"), std::string::npos);
}

TEST_F(OakFrameSourceTest, RejectsAnAbiVersionMismatch) {
    Fake::abi = PMT_OAK_ABI_VERSION + 1;
    OakFrameSource src(FastOptions(), Fake::Loader());
    Result r = src.Open();
    EXPECT_FALSE(r);
    EXPECT_NE(r.message.find("ABI"), std::string::npos);
}

TEST_F(OakFrameSourceTest, LoaderFailureIsReported) {
    OakFrameSource src(FastOptions(), [](const std::string&, pmt_oak_api_t*) { return Result::Fail("no plugin"); });
    Result r = src.Open();
    EXPECT_FALSE(r);
    EXPECT_EQ(r.message, "no plugin");
}

TEST(OakDefaultLoaderTest, MissingPluginGivesAnActionableMessage) {
    OakFrameSource src(OakOptions{}, OakFrameSource::DefaultLoader());
    OakOptions o;
    ASSERT_TRUE(OakOptions::Parse("oak:plugin=definitely_not_a_real_plugin_xyz.dll", &o));
    OakFrameSource src2(o, OakFrameSource::DefaultLoader());
    Result r = src2.Open();
    EXPECT_FALSE(r);
    EXPECT_NE(r.message.find("PMTRACK_BUILD_OAK_PLUGIN"), std::string::npos);
}

TEST(OakApiTest, LiveStartWithoutPluginFailsAsDeviceError) {
    pmt_config_t cfg;
    pmt_config_default(&cfg);
    std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "%s", "oak:plugin=definitely_not_a_real_plugin_xyz.dll");
    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(pmt_tracker_start(t), PMT_ERROR_DEVICE);
    EXPECT_NE(std::strstr(pmt_get_last_error(), "live device:"), nullptr);
    EXPECT_EQ(pmt_tracker_stop(t), PMT_OK);
    pmt_tracker_destroy(t);

    std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "%s", "oak:fps=999");
    t = pmt_tracker_create(&cfg);
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(pmt_tracker_start(t), PMT_ERROR_INVALID_ARGUMENT);
    pmt_tracker_destroy(t);
}
