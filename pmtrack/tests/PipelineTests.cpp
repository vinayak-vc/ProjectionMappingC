// Frame ring, synthetic source, snapshots, stats, tracker threading, debug images (cards M2-02 /
// M2-12).
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include "AllocCounter.h"
#include "PMTrack/C_API/TrackerAPI.h"
#include "PMTrack/Pipeline/FrameRing.h"
#include "PMTrack/Pipeline/SnapshotBuffer.h"
#include "PMTrack/Pipeline/StatsCollector.h"
#include "PMTrack/Pipeline/SyntheticFrameSource.h"

using namespace std::chrono_literals;

namespace {

pmt_tracker_t* CreateSynthetic(const char* spec = "synthetic:") {
    pmt_config_t cfg;
    pmt_config_default(&cfg);
    std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "%s", spec);
    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    EXPECT_NE(t, nullptr) << pmt_get_last_error();
    return t;
}

bool WaitForSeq(pmt_tracker_t* t, int64_t seq, std::chrono::milliseconds timeout = 5000ms) {
    const auto end = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < end) {
        if (pmt_tracker_latest_seq(t) >= seq)
            return true;
        std::this_thread::sleep_for(2ms);
    }
    return false;
}

// Objects published by the placeholder perception derive every field from one frame; any mix of two
// snapshots breaks one of these relations.
bool ObjectsConsistent(const pmt_object_t* o, int32_t n) {
    if (n != 3)
        return false;
    for (int i = 0; i < n; ++i) {
        if (o[i].trackId != i + 1)
            return false;
        if (o[i].x_mm - 10.0f * static_cast<float>(i) != o[0].x_mm)
            return false;
        if (o[i].y_mm != -o[0].x_mm)
            return false;
        if (o[i].deviceTimestampUs != o[0].deviceTimestampUs)
            return false;
        if (o[i].state != o[0].state)
            return false;
    }
    return true;
}

} // namespace

// ---------------------------------------------------------------- FrameRing

TEST(PMTrackFrameRing, DropsOldestWhenFull) {
    pmt::FrameRing ring(4, 4);
    for (int64_t s = 1; s <= 5; ++s) {
        pmt::Frame* f = ring.BeginWrite();
        ASSERT_NE(f, nullptr);
        f->seq = s;
        ring.CommitWrite(f);
    }
    EXPECT_EQ(ring.dropped(), 2);
    EXPECT_EQ(ring.queued(), 3);
    for (int64_t expect : {3, 4, 5}) {
        pmt::Frame* f = ring.TryRead();
        ASSERT_NE(f, nullptr);
        EXPECT_EQ(f->seq, expect);
        ring.ReleaseRead(f);
    }
    EXPECT_EQ(ring.TryRead(), nullptr);
}

TEST(PMTrackFrameRing, SlowConsumerKeepsHeldFrameIntact) {
    pmt::FrameRing ring(4, 4);
    pmt::Frame* a = ring.BeginWrite();
    a->seq = 1;
    ring.CommitWrite(a);
    pmt::Frame* held = ring.TryRead(); // consumer holds frame 1
    ASSERT_NE(held, nullptr);
    for (int64_t s = 2; s <= 10; ++s) { // producer runs ahead
        pmt::Frame* f = ring.BeginWrite();
        ASSERT_NE(f, nullptr);
        EXPECT_NE(f, held);
        f->seq = s;
        ring.CommitWrite(f);
    }
    EXPECT_EQ(held->seq, 1);
    EXPECT_EQ(ring.dropped(), 7); // 9 produced into 2 free slots (the third is held): 7 dropped
    ring.ReleaseRead(held);
    pmt::Frame* next = ring.TryRead();
    ASSERT_NE(next, nullptr);
    EXPECT_EQ(next->seq, 9); // oldest surviving of {9, 10}
    ring.ReleaseRead(next);
}

TEST(PMTrackFrameRing, AbortReturnsSlotAndShutdownWakesReader) {
    pmt::FrameRing ring(4, 4);
    pmt::Frame* f = ring.BeginWrite();
    ring.AbortWrite(f);
    EXPECT_EQ(ring.queued(), 0);

    std::atomic<bool> returned{false};
    std::thread reader([&] {
        EXPECT_EQ(ring.WaitRead(), nullptr);
        returned = true;
    });
    std::this_thread::sleep_for(30ms);
    EXPECT_FALSE(returned.load());
    ring.Shutdown();
    reader.join();
    EXPECT_TRUE(returned.load());
    EXPECT_EQ(ring.BeginWrite(), nullptr);
}

TEST(PMTrackFrameRing, ProducerConsumerNeverLosesOrder) {
    pmt::FrameRing ring(2, 2);
    const int kFrames = 2000;
    std::thread producer([&] {
        for (int64_t s = 1; s <= kFrames; ++s) {
            pmt::Frame* f = ring.BeginWrite();
            f->seq = s;
            ring.CommitWrite(f);
        }
        ring.Shutdown();
    });
    int64_t last = 0, got = 0;
    while (pmt::Frame* f = ring.WaitRead()) {
        EXPECT_GT(f->seq, last); // strictly increasing: drops allowed, reordering not
        last = f->seq;
        ++got;
        ring.ReleaseRead(f);
    }
    producer.join();
    EXPECT_EQ(got + ring.dropped(),
              kFrames); // every frame is either delivered or counted as dropped
    EXPECT_GE(got, 1);
}

// ---------------------------------------------------------------- Synthetic source

TEST(PMTrackSynthetic, ParsesOptions) {
    pmt::SyntheticOptions o;
    ASSERT_TRUE(pmt::SyntheticOptions::Parse("synthetic:", &o).ok);
    EXPECT_EQ(o.width, 320);
    EXPECT_DOUBLE_EQ(o.fps, 30.0);
    ASSERT_TRUE(pmt::SyntheticOptions::Parse("synthetic:fps=60,w=64,h=48,irEvery=2", &o).ok);
    EXPECT_DOUBLE_EQ(o.fps, 60.0);
    EXPECT_EQ(o.width, 64);
    EXPECT_EQ(o.irEvery, 2);
    EXPECT_FALSE(pmt::SyntheticOptions::Parse("synthetic:fps=0", &o).ok);
    EXPECT_FALSE(pmt::SyntheticOptions::Parse("synthetic:bogus=1", &o).ok);
    EXPECT_FALSE(pmt::SyntheticOptions::Parse("synthetic:fps", &o).ok);
    EXPECT_FALSE(pmt::SyntheticOptions::Parse("file.bin", &o).ok);
}

TEST(PMTrackSynthetic, DeterministicFramesAndTimestamps) {
    pmt::SyntheticOptions o;
    o.width = 32;
    o.height = 24;
    o.fps = 500;
    pmt::SyntheticFrameSource a(o), b(o);
    ASSERT_TRUE(a.Open().ok);
    ASSERT_TRUE(b.Open().ok);
    pmt::Frame fa, fb;
    fa.Allocate(32, 24);
    fb.Allocate(32, 24);
    for (int i = 1; i <= 5; ++i) {
        ASSERT_TRUE(a.Read(fa));
        ASSERT_TRUE(b.Read(fb));
        EXPECT_EQ(fa.seq, i);
        EXPECT_EQ(fa.deviceTimestampUs, i * 2000);
        EXPECT_EQ(fa.depthMm, fb.depthMm);
        EXPECT_EQ(fa.ir, fb.ir);
    }
    // Scene content: table depth about 1200 mm, with box pixels closer to the camera.
    uint16_t mn = 65535, mx = 0;
    for (uint16_t d : fa.depthMm) {
        mn = std::min(mn, d);
        mx = std::max(mx, d);
    }
    EXPECT_NEAR(mx, 1200, 1);
    EXPECT_LT(mn, 1190);
}

TEST(PMTrackSynthetic, PacesAtConfiguredRateAndCloseUnblocks) {
    pmt::SyntheticOptions o;
    o.width = 8;
    o.height = 8;
    o.fps = 100;
    pmt::SyntheticFrameSource s(o);
    ASSERT_TRUE(s.Open().ok);
    pmt::Frame f;
    f.Allocate(8, 8);
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; ++i)
        ASSERT_TRUE(s.Read(f));
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0)
            .count();
    EXPECT_GE(ms, 180); // 20 frames at 100 fps = 200 ms
    EXPECT_LT(ms, 600);

    pmt::SyntheticOptions slow = o;
    slow.fps = 1;
    pmt::SyntheticFrameSource s2(slow);
    ASSERT_TRUE(s2.Open().ok);
    std::thread closer([&] {
        std::this_thread::sleep_for(30ms);
        s2.Close();
    });
    const auto t1 = std::chrono::steady_clock::now();
    EXPECT_FALSE(s2.Read(f));
    EXPECT_LT(std::chrono::steady_clock::now() - t1, 500ms);
    closer.join();
}

// ---------------------------------------------------------------- SnapshotBuffer

TEST(PMTrackSnapshot, PublishReadAndTruncate) {
    pmt::SnapshotBuffer sb;
    pmt_object_t out[4];
    int32_t n = -1;
    int64_t seq = -1, ts = -1;
    EXPECT_FALSE(sb.Read(out, 4, &n, &seq, &ts));
    EXPECT_EQ(n, 0);
    EXPECT_EQ(seq, 0);

    pmt_object_t objs[3];
    std::memset(objs, 0, sizeof objs);
    for (int i = 0; i < 3; ++i)
        objs[i].trackId = i + 1;
    sb.Publish(7, 1234, objs, 3);
    ASSERT_TRUE(sb.Read(out, 4, &n, &seq, &ts));
    EXPECT_EQ(n, 3);
    EXPECT_EQ(seq, 7);
    EXPECT_EQ(ts, 1234);
    EXPECT_EQ(out[2].trackId, 3);
    EXPECT_EQ(sb.LatestSeq(), 7);

    ASSERT_TRUE(sb.Read(out, 2, &n, &seq, &ts)); // capacity smaller than count
    EXPECT_EQ(n, 2);
    sb.Publish(8, 99, objs, 0);
    ASSERT_TRUE(sb.Read(out, 4, &n, &seq, &ts));
    EXPECT_EQ(n, 0);
    EXPECT_EQ(seq, 8);
}

TEST(PMTrackSnapshot, ReadersNeverSeeTornSnapshots) {
    pmt::SnapshotBuffer sb;
    std::atomic<bool> stop{false};
    std::atomic<long long> reads{0}, torn{0}, nonMonotonic{0};
    std::vector<std::thread> readers;
    for (int r = 0; r < 4; ++r) {
        readers.emplace_back([&] {
            pmt_object_t out[pmt::SnapshotBuffer::kMaxObjects];
            int64_t lastSeq = 0;
            while (!stop.load()) {
                int32_t n = 0;
                int64_t seq = 0, ts = 0;
                if (!sb.Read(out, pmt::SnapshotBuffer::kMaxObjects, &n, &seq, &ts))
                    continue;
                // Each snapshot k has n = 1 + k % 10 objects all carrying trackId = k.
                bool ok = n == 1 + static_cast<int32_t>(seq % 10) && ts == seq * 1000;
                for (int32_t i = 0; i < n && ok; ++i)
                    ok = out[i].trackId == static_cast<int32_t>(seq) &&
                         out[i].deviceTimestampUs == ts;
                if (!ok)
                    ++torn;
                if (seq < lastSeq)
                    ++nonMonotonic;
                lastSeq = seq;
                ++reads;
            }
        });
    }
    std::thread writer([&] {
        pmt_object_t objs[10];
        for (int64_t k = 1; k <= 200000; ++k) {
            const int32_t n = 1 + static_cast<int32_t>(k % 10);
            std::memset(objs, 0, sizeof objs);
            for (int32_t i = 0; i < n; ++i) {
                objs[i].trackId = static_cast<int32_t>(k);
                objs[i].deviceTimestampUs = k * 1000;
            }
            sb.Publish(k, k * 1000, objs, n);
        }
    });
    writer.join();
    stop = true;
    for (auto& t : readers)
        t.join();
    EXPECT_GT(reads.load(), 1000);
    EXPECT_EQ(torn.load(), 0);
    EXPECT_EQ(nonMonotonic.load(), 0);
}

// ---------------------------------------------------------------- StatsCollector

TEST(PMTrackStats, PercentilesOverWindow) {
    pmt::StatsCollector s;
    for (int i = 1; i <= 100; ++i)
        s.OnProcessed(static_cast<float>(i), static_cast<float>(i) * 2.0f, i, i * 10, 3);
    const pmt::StatsReport r = s.Report(0);
    EXPECT_NEAR(r.perceptionP50Ms, 50.0f, 1.5f);
    EXPECT_NEAR(r.perceptionP95Ms, 95.0f, 1.5f);
    EXPECT_NEAR(r.latencyP50Ms, 100.0f, 3.0f);
    EXPECT_EQ(r.seq, 100);
    EXPECT_EQ(r.deviceTimestampUs, 1000);
    EXPECT_EQ(r.objectCount, 3);
}

TEST(PMTrackStats, WindowSlidesAndFpsAges) {
    pmt::StatsCollector s;
    for (int i = 0; i < pmt::StatsCollector::kWindow; ++i)
        s.OnProcessed(100.0f, 1.0f, i, 0, 0);
    for (int i = 0; i < pmt::StatsCollector::kWindow; ++i)
        s.OnProcessed(1.0f, 1.0f, i, 0, 0);
    EXPECT_NEAR(s.Report(0).perceptionP95Ms, 1.0f, 1e-6f); // old samples fully slid out

    // 100 arrivals 10 ms apart (100 fps), depth only.
    pmt::StatsCollector f;
    int64_t t = 1000000;
    for (int i = 0; i < 101; ++i, t += 10000)
        f.OnFrameArrived(true, false, t);
    const pmt::StatsReport r = f.Report(t);
    EXPECT_NEAR(r.depthFps, 100.0f, 5.0f);
    EXPECT_EQ(r.irFps, 0.0f);
    EXPECT_EQ(f.Report(t + 5000000).depthFps, 0.0f); // stream stalled: ages to zero
}

TEST(PMTrackStats, ResetClears) {
    pmt::StatsCollector s;
    s.OnProcessed(5, 5, 1, 1, 1);
    s.SetDropped(9);
    s.Reset();
    const pmt::StatsReport r = s.Report(0);
    EXPECT_EQ(r.seq, 0);
    EXPECT_EQ(r.droppedFrames, 0);
    EXPECT_EQ(r.perceptionP95Ms, 0.0f);
}

// ---------------------------------------------------------------- Tracker lifecycle through the C
// API

TEST(PMTrackTracker, LiveDeviceWithoutPluginFailsAndBadReplayFails) {
    pmt_config_t cfg;
    pmt_config_default(&cfg);
    // Explicit missing plugin so the result never depends on a plugin or camera being installed.
    std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "oak:plugin=definitely_not_a_real_plugin_xyz.dll");
    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(pmt_tracker_start(t), PMT_ERROR_DEVICE);
    EXPECT_NE(std::strstr(pmt_get_last_error(), "live device:"), nullptr);
    // A replay path that is not a session folder fails with an I/O error naming the replay.
    std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "no_such_session_folder");
    pmt_tracker_destroy(t);
    t = pmt_tracker_create(&cfg);
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(pmt_tracker_start(t), PMT_ERROR_IO);
    EXPECT_NE(std::strstr(pmt_get_last_error(), "replay"), nullptr);
    pmt_tracker_destroy(t);
}

TEST(PMTrackTracker, BadSyntheticSpecIsInvalidArgument) {
    pmt_tracker_t* t = CreateSynthetic("synthetic:fps=banana");
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(pmt_tracker_start(t), PMT_ERROR_INVALID_ARGUMENT);
    pmt_tracker_destroy(t);
}

TEST(PMTrackTracker, SyntheticProducesConsistentSnapshotsAndStats) {
    pmt_tracker_t* t = CreateSynthetic("synthetic:fps=100,w=64,h=48");
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(pmt_tracker_start(t), PMT_OK);
    ASSERT_TRUE(WaitForSeq(t, 100)); // ~1 s
    pmt_object_t objs[8];
    int32_t n = 0;
    int64_t seq = 0;
    ASSERT_EQ(pmt_tracker_get_objects(t, objs, 8, &n, &seq), PMT_OK);
    EXPECT_GE(seq, 100);
    EXPECT_TRUE(ObjectsConsistent(objs, n));
    EXPECT_EQ(objs[0].state, PMT_STATE_PLACED);
    EXPECT_STREQ(objs[0].typeId, "synthetic.box");

    pmt_stats_ex_t st;
    ASSERT_EQ(pmt_tracker_get_stats_ex(t, &st), PMT_OK);
    std::printf("[stats] depthFps=%.1f irFps=%.1f perception p50=%.3f p95=%.3f ms latency p50=%.3f "
                "p95=%.3f ms dropped=%d\n",
                st.base.depthFps, st.base.irFps, st.perceptionP50Ms, st.perceptionP95Ms,
                st.latencyP50Ms, st.latencyP95Ms, st.base.droppedFrames);
    EXPECT_NEAR(st.base.depthFps, 100.0f, 35.0f);
    EXPECT_NEAR(st.base.irFps, 100.0f, 35.0f);
    EXPECT_GT(st.perceptionP50Ms, 0.0f);
    EXPECT_GE(st.perceptionP95Ms, st.perceptionP50Ms);
    EXPECT_GE(st.latencyP50Ms, 0.0f);
    EXPECT_LT(st.latencyP50Ms, 200.0f);
    EXPECT_EQ(st.base.deviceState, 1);
    EXPECT_EQ(st.objectCount, 3);
    EXPECT_GT(st.base.deviceTimestampUs, 0);

    pmt_stats_t base;
    ASSERT_EQ(pmt_tracker_get_stats(t, &base), PMT_OK);
    EXPECT_EQ(base.deviceState, 1);
    EXPECT_GT(base.seq, 0);

    EXPECT_EQ(pmt_tracker_stop(t), PMT_OK);
    ASSERT_EQ(pmt_tracker_get_stats(t, &base), PMT_OK);
    EXPECT_EQ(base.deviceState, 0);
    ASSERT_EQ(pmt_tracker_get_objects(t, objs, 8, &n, &seq), PMT_OK);
    EXPECT_EQ(n, 0); // stop publishes an empty snapshot
    pmt_tracker_destroy(t);
}

TEST(PMTrackTracker, IrStreamRateIndependentOfDepth) {
    pmt_tracker_t* t = CreateSynthetic("synthetic:fps=100,w=32,h=24,irEvery=4");
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(pmt_tracker_start(t), PMT_OK);
    ASSERT_TRUE(WaitForSeq(t, 150));
    pmt_stats_t st;
    ASSERT_EQ(pmt_tracker_get_stats(t, &st), PMT_OK);
    EXPECT_NEAR(st.depthFps, 100.0f, 35.0f);
    EXPECT_NEAR(st.irFps, 25.0f, 12.0f);
    pmt_tracker_destroy(t);
}

TEST(PMTrackTracker, StartStopRestartManyTimesAndIdempotence) {
    pmt_tracker_t* t = CreateSynthetic("synthetic:fps=500,w=16,h=16");
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(pmt_tracker_stop(t), PMT_OK); // stop before start is a no-op
    int64_t lastSeq = 0;
    for (int i = 0; i < 25; ++i) {
        ASSERT_EQ(pmt_tracker_start(t), PMT_OK) << "iteration " << i;
        EXPECT_EQ(pmt_tracker_start(t), PMT_OK); // already running
        ASSERT_TRUE(WaitForSeq(t, lastSeq + 3)) << "iteration " << i;
        ASSERT_EQ(pmt_tracker_stop(t), PMT_OK);
        EXPECT_EQ(pmt_tracker_stop(t), PMT_OK); // already stopped
        const int64_t seq = pmt_tracker_latest_seq(t);
        EXPECT_GT(seq, lastSeq); // snapshot sequence is monotonic across restarts
        lastSeq = seq;
        std::this_thread::sleep_for(5ms);
        EXPECT_EQ(pmt_tracker_latest_seq(t), seq); // nothing runs after stop
    }
    pmt_tracker_destroy(t);
}

TEST(PMTrackTracker, DestroyWhileRunningJoinsThreads) {
    for (int i = 0; i < 10; ++i) {
        pmt_tracker_t* t = CreateSynthetic("synthetic:fps=300,w=16,h=16");
        ASSERT_NE(t, nullptr);
        ASSERT_EQ(pmt_tracker_start(t), PMT_OK);
        std::this_thread::sleep_for(10ms);
        pmt_tracker_destroy(t); // must not hang or crash
    }
    SUCCEED();
}

TEST(PMTrackTracker, ReadersHammeringGetObjectsSeeOnlyConsistentSnapshots) {
    pmt_tracker_t* t = CreateSynthetic("synthetic:fps=400,w=24,h=16");
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(pmt_tracker_start(t), PMT_OK);
    std::atomic<bool> stop{false};
    std::atomic<long long> reads{0}, bad{0}, regress{0};
    std::vector<std::thread> readers;
    for (int r = 0; r < 4; ++r) {
        readers.emplace_back([&] {
            pmt_object_t objs[8];
            int64_t last = 0;
            while (!stop.load()) {
                int32_t n = 0;
                int64_t seq = 0;
                if (pmt_tracker_get_objects(t, objs, 8, &n, &seq) != PMT_OK) {
                    ++bad;
                    continue;
                }
                if (n != 0 && !ObjectsConsistent(objs, n))
                    ++bad;
                if (seq < last)
                    ++regress;
                last = seq;
                pmt_stats_t st;
                if (pmt_tracker_get_stats(t, &st) != PMT_OK)
                    ++bad;
                ++reads;
            }
        });
    }
    std::this_thread::sleep_for(700ms);
    stop = true;
    for (auto& th : readers)
        th.join();
    EXPECT_GT(reads.load(), 100);
    EXPECT_EQ(bad.load(), 0);
    EXPECT_EQ(regress.load(), 0);
    pmt_tracker_destroy(t);
}

TEST(PMTrackTracker, AllocationCounterActuallyCounts) {
    pmt_test::g_allocCount = 0;
    pmt_test::g_countAllocs = true;
    auto* p = new int[16];
    pmt_test::g_countAllocs = false;
    delete[] p;
    EXPECT_GE(pmt_test::g_allocCount.load(), 1);
}

TEST(PMTrackTracker, NoHeapAllocationPerFrameAfterWarmup) {
    pmt_tracker_t* t = CreateSynthetic("synthetic:fps=400,w=64,h=48");
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(pmt_tracker_start(t), PMT_OK);
    ASSERT_TRUE(WaitForSeq(t, 40)); // warm-up: state transitions, first stats, first debug images
    const int64_t before = pmt_tracker_latest_seq(t);

    pmt_test::g_allocCount = 0;
    pmt_test::g_countAllocs = true;
    // Wait for a frame COUNT (not a fixed time): under parallel ctest or GPU load a fixed
    // 400 ms window sometimes covered exactly 50 frames and flaked. Polling latest_seq and
    // sleeping do not allocate, so only the pipeline threads can bump the counter.
    constexpr int64_t kMinFrames = 60;
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (pmt_tracker_latest_seq(t) - before < kMinFrames && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(10ms);
    }
    pmt_test::g_countAllocs = false;

    const int64_t frames = pmt_tracker_latest_seq(t) - before;
    EXPECT_GE(frames, kMinFrames) << "window must cover many frames";
    EXPECT_EQ(pmt_test::g_allocCount.load(), 0)
        << "heap allocations on the capture/perception threads over " << frames << " frames";
    pmt_tracker_destroy(t);
}

// ---------------------------------------------------------------- Debug images (M2-12)

TEST(PMTrackDebugImage, NoImageBeforeFirstFrameThenValidImages) {
    pmt_tracker_t* t = CreateSynthetic("synthetic:fps=100,w=64,h=48");
    ASSERT_NE(t, nullptr);
    int32_t w = -1, h = -1;
    ASSERT_EQ(pmt_tracker_copy_debug_image(t, PMT_IMAGE_DEPTH, nullptr, 0, &w, &h), PMT_OK);
    EXPECT_EQ(w, 0);
    EXPECT_EQ(h, 0);

    ASSERT_EQ(pmt_tracker_start(t), PMT_OK);
    ASSERT_TRUE(WaitForSeq(t, 5));

    ASSERT_EQ(pmt_tracker_copy_debug_image(t, PMT_IMAGE_DEPTH, nullptr, 0, &w, &h),
              PMT_OK); // size query
    EXPECT_EQ(w, 64);
    EXPECT_EQ(h, 48);

    std::vector<uint8_t> depth(64 * 48), ir(64 * 48), height(64 * 48);
    ASSERT_EQ(pmt_tracker_copy_debug_image(t, PMT_IMAGE_DEPTH, depth.data(), depth.size(), &w, &h),
              PMT_OK);
    ASSERT_EQ(pmt_tracker_copy_debug_image(t, PMT_IMAGE_IR, ir.data(), ir.size(), &w, &h), PMT_OK);
    ASSERT_EQ(
        pmt_tracker_copy_debug_image(t, PMT_IMAGE_HEIGHT, height.data(), height.size(), &w, &h),
        PMT_OK);

    // Background (table) is ~1200 mm -> mid-grey depth, zero height; boxes are higher than the
    // table.
    int maxHeight = 0, zeroHeight = 0;
    for (uint8_t v : height) {
        maxHeight = std::max<int>(maxHeight, v);
        zeroHeight += (v <= 4) ? 1 : 0;
    }
    EXPECT_GT(maxHeight, 100);          // 30..60 mm boxes at 4 levels/mm
    EXPECT_GT(zeroHeight, 64 * 48 / 2); // most of the table is flat
    int irMax = 0;
    for (uint8_t v : ir)
        irMax = std::max<int>(irMax, v);
    EXPECT_GT(irMax, 190);
    EXPECT_NEAR(depth[0], (1200 - 1100) * 255 / 200, 3);
    pmt_tracker_destroy(t);
}

TEST(PMTrackDebugImage, ValidatesBufferSizesAndSelectors) {
    pmt_tracker_t* t = CreateSynthetic("synthetic:fps=100,w=32,h=24");
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(pmt_tracker_start(t), PMT_OK);
    ASSERT_TRUE(WaitForSeq(t, 3));
    std::vector<uint8_t> small(10);
    int32_t w = 0, h = 0;
    EXPECT_EQ(pmt_tracker_copy_debug_image(t, PMT_IMAGE_IR, small.data(), small.size(), &w, &h),
              PMT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(w, 32); // size still reported so the caller can resize
    EXPECT_EQ(h, 24);
    EXPECT_NE(std::strstr(pmt_get_last_error(), "buffer too small"), nullptr);
    EXPECT_EQ(pmt_tracker_copy_debug_image(t, PMT_IMAGE_IR, nullptr, 5, &w, &h),
              PMT_ERROR_INVALID_ARGUMENT); // null buf, cap != 0
    EXPECT_EQ(pmt_tracker_copy_debug_image(t, 99, small.data(), small.size(), &w, &h),
              PMT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(pmt_tracker_copy_debug_image(t, -1, small.data(), small.size(), &w, &h),
              PMT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(pmt_tracker_copy_debug_image(t, PMT_IMAGE_COLOUR, small.data(), small.size(), &w, &h),
              PMT_ERROR_DEVICE);
    EXPECT_EQ(
        pmt_tracker_copy_debug_image(t, PMT_IMAGE_IR, small.data(), small.size(), nullptr, &h),
        PMT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(
        pmt_tracker_copy_debug_image(nullptr, PMT_IMAGE_IR, small.data(), small.size(), &w, &h),
        PMT_ERROR_INVALID_HANDLE);
    pmt_tracker_destroy(t);
}

TEST(PMTrackDebugImage, CopyWhileRunningIsSafe) {
    pmt_tracker_t* t = CreateSynthetic("synthetic:fps=300,w=48,h=32");
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(pmt_tracker_start(t), PMT_OK);
    ASSERT_TRUE(WaitForSeq(t, 3));
    std::vector<uint8_t> buf(48 * 32);
    int32_t w, h;
    for (int i = 0; i < 300; ++i) {
        ASSERT_EQ(pmt_tracker_copy_debug_image(t, i % 2 ? PMT_IMAGE_DEPTH : PMT_IMAGE_HEIGHT,
                                               buf.data(), buf.size(), &w, &h),
                  PMT_OK);
    }
    pmt_tracker_destroy(t);
}

TEST(PMTrackStatsEx, NullAndHandleValidation) {
    pmt_stats_ex_t st;
    EXPECT_EQ(pmt_tracker_get_stats_ex(nullptr, &st), PMT_ERROR_INVALID_HANDLE);
    pmt_config_t cfg;
    pmt_config_default(&cfg);
    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(pmt_tracker_get_stats_ex(t, nullptr), PMT_ERROR_INVALID_ARGUMENT);
    ASSERT_EQ(pmt_tracker_get_stats_ex(t, &st), PMT_OK);
    EXPECT_EQ(st.objectCount, 0);
    pmt_tracker_destroy(t);
}
