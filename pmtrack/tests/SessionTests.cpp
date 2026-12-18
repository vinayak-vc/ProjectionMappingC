// Session format v1 reader/writer, ReplayFrameSource, recording through the C API (card M2-03).
#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>

#include "PMTrack/C_API/TrackerAPI.h"
#include "PMTrack/Pipeline/ReplayFrameSource.h"
#include "PMTrack/Pipeline/SyntheticFrameSource.h"
#include "PMTrack/Pipeline/TrackerCore.h"
#include "PMTrack/Record/Session.h"

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

std::string DataDir() {
    return std::string(PMTRACK_TEST_DATA_DIR);
}
std::string MiniSession() {
    return DataDir() + "/sessions/py_mini";
}

// Unique scratch folder removed at the end of the test.
struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        path = fs::temp_directory_path() / ("pmtrack_" + tag + "_" +
                                            std::to_string(std::chrono::steady_clock::now()
                                                               .time_since_epoch()
                                                               .count()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string str(const std::string& sub = "") const {
        return (sub.empty() ? path : path / sub).string();
    }
};

nlohmann::json LoadExpected() {
    std::ifstream in(MiniSession() + "/expected.json");
    return nlohmann::json::parse(in);
}

bool WaitState(pmt_tracker_t* t, int32_t state, std::chrono::milliseconds timeout = 20000ms) {
    const auto end = std::chrono::steady_clock::now() + timeout;
    pmt_stats_t st{};
    while (std::chrono::steady_clock::now() < end) {
        pmt_tracker_get_stats(t, &st);
        if (st.deviceState == state)
            return true;
        std::this_thread::sleep_for(2ms);
    }
    return false;
}

pmt_tracker_t* CreateWithReplay(const std::string& spec) {
    pmt_config_t cfg;
    pmt_config_default(&cfg);
    std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "%s", spec.c_str());
    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    EXPECT_NE(t, nullptr) << pmt_get_last_error();
    return t;
}

} // namespace

// ------------------------------------------------------------ reader (Python-written session)

TEST(PMTrackSession, ReadsPythonSessionBitExact) {
    pmt::SessionReader r;
    ASSERT_TRUE(r.Open(MiniSession())) << "open failed";
    EXPECT_EQ(r.status(), "complete");
    ASSERT_EQ(r.streams().size(), 3u);
    const nlohmann::json exp = LoadExpected();
    size_t checked = 0;
    for (size_t si = 0; si < r.streams().size(); ++si) {
        const pmt::SessionStream& st = r.streams()[si];
        const auto& rows = exp.at(st.name);
        ASSERT_EQ(r.records(static_cast<int>(si)).size(), rows.size()) << st.name;
        std::vector<uint8_t> raw;
        for (size_t k = 0; k < rows.size(); ++k) {
            const pmt::FrameRecord& rec = r.records(static_cast<int>(si))[k];
            EXPECT_EQ(rec.seq, rows[k].at("seq").get<int64_t>());
            EXPECT_EQ(rec.deviceTsUs, rows[k].at("device_ts_us").get<int64_t>());
            bool crcOk = false;
            ASSERT_TRUE(r.ReadFrame(static_cast<int>(si), k, &raw, &crcOk)) << st.name << " " << k;
            EXPECT_TRUE(crcOk) << st.name << " row " << k;
            EXPECT_EQ(raw.size(), st.rawBytes());
            // Independent of the CSV: the CRC the Python tool computed over the pixels.
            EXPECT_EQ(pmt::Crc32(raw.data(), raw.size()), rows[k].at("crc32").get<uint32_t>());
            ++checked;
        }
    }
    EXPECT_EQ(checked, 18u);
    EXPECT_EQ(r.streams()[static_cast<size_t>(r.FindStream("depth"))].format,
              pmt::PixelFormat::DepthU16Mm);
    EXPECT_EQ(r.streams()[static_cast<size_t>(r.FindStream("colour"))].format, pmt::PixelFormat::Nv12);
    EXPECT_FALSE(r.streams()[static_cast<size_t>(r.FindStream("colour"))].zlib);
    EXPECT_TRUE(r.streams()[static_cast<size_t>(r.FindStream("depth"))].zlib);
}

TEST(PMTrackSession, ReadsCalibrationIntrinsics) {
    pmt::SessionReader r;
    ASSERT_TRUE(r.Open(MiniSession()));
    pmt::SessionCamera cam;
    ASSERT_TRUE(r.Camera("CAM_B", &cam));
    EXPECT_NEAR(cam.lens.fx(), 574.3, 1.0); // OAK-D-PRO-W-97 factory value
    EXPECT_EQ(cam.width, 1280);
    EXPECT_FALSE(r.Camera("CAM_Z", &cam));
}

TEST(PMTrackSession, RejectsBadSessions) {
    pmt::SessionReader r;
    EXPECT_FALSE(r.Open(DataDir() + "/sessions/does_not_exist"));
    TempDir d("badschema");
    {
        std::ofstream o(d.path / "index.json");
        o << R"({"schema":"pmartgen.session/2","streams":[]})";
    }
    pmt::Result res = r.Open(d.str());
    ASSERT_FALSE(res);
    EXPECT_NE(res.message.find("schema"), std::string::npos);
}

TEST(PMTrackSession, ToleratesTruncatedSession) {
    TempDir d("trunc");
    fs::copy(MiniSession(), d.path, fs::copy_options::recursive);
    // Cut the depth payload file in the middle of frame 3 and add a half-written CSV row.
    pmt::SessionReader full;
    ASSERT_TRUE(full.Open(MiniSession()));
    const int ds = full.FindStream("depth");
    const auto& rec = full.records(ds);
    const uintmax_t cut = rec[3].offset + rec[3].storedLen / 2;
    fs::resize_file(d.path / "depth.bin", cut);
    {
        std::ofstream o(d.path / "depth.frames.csv", std::ios::app | std::ios::binary);
        o << "99,12";
    }
    pmt::SessionReader r;
    ASSERT_TRUE(r.Open(d.str()));
    EXPECT_EQ(r.records(r.FindStream("depth")).size(), 3u);
    EXPECT_GE(r.droppedRows(), 1);
    EXPECT_EQ(r.records(r.FindStream("mono")).size(), 6u);
}

// ------------------------------------------------------------ writer round trip

TEST(PMTrackSession, WriterReaderRoundTrip) {
    TempDir d("rt");
    pmt::SessionStream depth, mono, colour;
    depth.name = "depth";
    depth.socket = "CAM_B";
    depth.width = 40;
    depth.height = 30;
    depth.format = pmt::PixelFormat::DepthU16Mm;
    mono = depth;
    mono.name = "mono";
    mono.format = pmt::PixelFormat::Gray8;
    colour = depth;
    colour.name = "colour";
    colour.socket = "CAM_A";
    colour.format = pmt::PixelFormat::Nv12;
    colour.zlib = false;
    const std::string dir = d.str("s");
    std::mt19937 rng(7);
    std::vector<std::vector<uint8_t>> sent[3];
    {
        pmt::SessionWriter w;
        ASSERT_TRUE(w.Open(dir, {depth, mono, colour}, R"({"image_size":[40,30]})", 3));
        EXPECT_FALSE(pmt::SessionWriter().Open(dir, {depth}, "", 1)); // refuses to overwrite
        for (int i = 0; i < 5; ++i) {
            for (int s = 0; s < 3; ++s) {
                const size_t n = w.isOpen() ? static_cast<size_t>(s == 0 ? 2400 : s == 1 ? 1200 : 1800) : size_t{0};
                std::vector<uint8_t> raw(n);
                for (auto& b : raw) // compressible but not trivial
                    b = static_cast<uint8_t>((rng() % 7 == 0) ? rng() : i * 3 + s);
                ASSERT_TRUE(w.WriteFrame(s, 10 + i * 2, 1000 + i * 33333, 5000 + i, 7000 + i,
                                         raw.data(), raw.size(), 8000, 400));
                sent[s].push_back(std::move(raw));
            }
        }
        EXPECT_EQ(w.framesWritten(0), 5);
        EXPECT_FALSE(w.WriteFrame(0, 99, 1, 1, 1, sent[0][0].data(), 5)); // wrong size rejected
        ASSERT_TRUE(w.Close("complete", "user"));
    }
    pmt::SessionReader r;
    ASSERT_TRUE(r.Open(dir));
    EXPECT_EQ(r.status(), "complete");
    for (int s = 0; s < 3; ++s) {
        ASSERT_EQ(r.records(s).size(), 5u);
        for (size_t k = 0; k < 5; ++k) {
            std::vector<uint8_t> raw;
            bool ok = false;
            ASSERT_TRUE(r.ReadFrame(s, k, &raw, &ok));
            EXPECT_TRUE(ok);
            EXPECT_EQ(raw, sent[s][k]);
            EXPECT_EQ(r.records(s)[k].seq, 10 + static_cast<int64_t>(k) * 2);
            EXPECT_EQ(r.records(s)[k].exposureUs, 8000);
        }
    }
    // zlib streams are smaller than raw for this data, the raw colour stream is exactly raw.
    EXPECT_LT(r.records(0)[0].storedLen, r.records(0)[0].rawLen);
    EXPECT_EQ(r.records(2)[0].storedLen, r.records(2)[0].rawLen);
    // index.json carries the stats a Python reader expects.
    std::ifstream in(dir + "/index.json");
    const nlohmann::json idx = nlohmann::json::parse(in);
    EXPECT_EQ(idx["schema"], "pmartgen.session/1");
    EXPECT_EQ(idx["stats"]["streams"]["depth"]["frames_written"], 5);
    EXPECT_EQ(idx["stats"]["streams"]["depth"]["seq_gaps"], 4);
}

// ------------------------------------------------------------ ReplayFrameSource

TEST(PMTrackReplay, ParsesOptions) {
    pmt::ReplayOptions o;
    ASSERT_TRUE(pmt::ReplayOptions::Parse("C:/rec/s1?fast,loop", &o));
    EXPECT_EQ(o.dir, "C:/rec/s1");
    EXPECT_TRUE(o.fast);
    EXPECT_TRUE(o.loop);
    ASSERT_TRUE(pmt::ReplayOptions::Parse("s?speed=2.5", &o));
    EXPECT_DOUBLE_EQ(o.speed, 2.5);
    EXPECT_FALSE(pmt::ReplayOptions::Parse("s?warp", &o));
    EXPECT_FALSE(pmt::ReplayOptions::Parse("s?speed=0", &o));
    EXPECT_FALSE(pmt::ReplayOptions::Parse("?fast", &o));
}

TEST(PMTrackReplay, SourceDeliversRecordedFramesBitExact) {
    pmt::ReplayOptions o;
    ASSERT_TRUE(pmt::ReplayOptions::Parse(MiniSession() + "?fast", &o));
    pmt::ReplayFrameSource src(o);
    ASSERT_TRUE(src.Open());
    EXPECT_EQ(src.Width(), 320);
    EXPECT_EQ(src.Height(), 200);
    EXPECT_EQ(src.frameCount(), 6u);
    EXPECT_TRUE(src.Lossless());
    const nlohmann::json exp = LoadExpected();
    pmt::Frame f;
    f.Allocate(src.Width(), src.Height());
    int64_t firstTs = exp["depth"][0]["device_ts_us"].get<int64_t>();
    for (size_t k = 0; k < 6; ++k) {
        ASSERT_TRUE(src.Read(f));
        EXPECT_TRUE(f.hasDepth);
        EXPECT_TRUE(f.hasIr);
        EXPECT_EQ(f.seq, static_cast<int64_t>(k) + 1);
        EXPECT_EQ(f.deviceTimestampUs, exp["depth"][k]["device_ts_us"].get<int64_t>() - firstTs);
        EXPECT_EQ(pmt::Crc32(reinterpret_cast<const uint8_t*>(f.depthMm.data()),
                             f.depthMm.size() * 2),
                  exp["depth"][k]["crc32"].get<uint32_t>());
        EXPECT_EQ(pmt::Crc32(f.ir.data(), f.ir.size()), exp["mono"][k]["crc32"].get<uint32_t>());
    }
    EXPECT_FALSE(src.Read(f)); // end of session
    EXPECT_EQ(src.crcErrors(), 0);
}

TEST(PMTrackReplay, TimedReplayKeepsRecordedPacing) {
    pmt::ReplayOptions o;
    ASSERT_TRUE(pmt::ReplayOptions::Parse(MiniSession(), &o)); // 6 frames, 33.3 ms apart
    pmt::ReplayFrameSource src(o);
    ASSERT_TRUE(src.Open());
    pmt::Frame f;
    f.Allocate(src.Width(), src.Height());
    const auto t0 = std::chrono::steady_clock::now();
    int n = 0;
    while (src.Read(f))
        ++n;
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0)
                        .count();
    EXPECT_EQ(n, 6);
    EXPECT_GE(ms, 150); // 5 intervals of 33 ms
}

TEST(PMTrackReplay, CloseUnblocksAndLoopContinues) {
    pmt::ReplayOptions o;
    ASSERT_TRUE(pmt::ReplayOptions::Parse(MiniSession() + "?fast,loop", &o));
    pmt::ReplayFrameSource src(o);
    ASSERT_TRUE(src.Open());
    pmt::Frame f;
    f.Allocate(src.Width(), src.Height());
    int64_t lastTs = -1;
    for (int i = 0; i < 20; ++i) {
        ASSERT_TRUE(src.Read(f));
        EXPECT_GT(f.deviceTimestampUs, lastTs); // timeline keeps increasing across passes
        lastTs = f.deviceTimestampUs;
    }
    src.Close();
    EXPECT_FALSE(src.Read(f));
}

// ------------------------------------------------------------ tracker + C API

TEST(PMTrackReplay, TrackerReplaysSessionAndReportsEnd) {
    pmt_tracker_t* t = CreateWithReplay(MiniSession() + "?fast");
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(pmt_tracker_start(t), PMT_OK) << pmt_get_last_error();
    ASSERT_TRUE(WaitState(t, 2));
    pmt_stats_ex_t st{};
    pmt_tracker_get_stats_ex(t, &st);
    EXPECT_EQ(pmt_tracker_latest_seq(t), 6);
    EXPECT_EQ(st.base.droppedFrames, 0);
    pmt_tracker_destroy(t);
}

TEST(PMTrackReplay, FastReplayIsDeterministic) {
    auto run = [] {
        std::vector<std::string> log;
        pmt_config_t cfg;
        pmt_config_default(&cfg);
        std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "%s?fast", MiniSession().c_str());
        pmt::TrackerCore core(cfg);
        pmt_status_t st = PMT_OK;
        EXPECT_TRUE(core.Init(&st));
        core.SetSnapshotObserver([&](int64_t seq, int64_t ts, const pmt_object_t* o, int32_t n) {
            char head[64];
            std::snprintf(head, sizeof head, "%lld/%lld/%d:", static_cast<long long>(seq),
                          static_cast<long long>(ts), n);
            std::string s = head;
            s.append(reinterpret_cast<const char*>(o), sizeof(pmt_object_t) * static_cast<size_t>(n));
            log.push_back(std::move(s));
        });
        EXPECT_TRUE(core.Start(&st));
        const auto end = std::chrono::steady_clock::now() + 20s;
        while (core.Stats().deviceState != 2 && std::chrono::steady_clock::now() < end)
            std::this_thread::sleep_for(2ms);
        core.Stop();
        return log;
    };
    const auto a = run();
    const auto b = run();
    ASSERT_GE(a.size(), 6u);
    EXPECT_EQ(a, b);
}

TEST(PMTrackReplay, MissingSessionIsAnIoError) {
    pmt_tracker_t* t = CreateWithReplay(DataDir() + "/sessions/nope");
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(pmt_tracker_start(t), PMT_ERROR_IO);
    EXPECT_NE(std::strstr(pmt_get_last_error(), "replay"), nullptr);
    pmt_tracker_destroy(t);
}

TEST(PMTrackRecord, ApiArgumentChecks) {
    EXPECT_EQ(pmt_record_start(nullptr, "x"), PMT_ERROR_INVALID_HANDLE);
    EXPECT_EQ(pmt_record_stop(nullptr), PMT_ERROR_INVALID_HANDLE);
    pmt_config_t cfg;
    pmt_config_default(&cfg);
    std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "synthetic:fps=200,w=32,h=24");
    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    ASSERT_NE(t, nullptr);
    TempDir d("recargs");
    EXPECT_EQ(pmt_record_start(t, d.str("a").c_str()), PMT_ERROR_DEVICE); // not started
    EXPECT_EQ(pmt_record_stop(t), PMT_OK);                               // nothing active
    ASSERT_EQ(pmt_tracker_start(t), PMT_OK);
    EXPECT_EQ(pmt_record_start(t, nullptr), PMT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(pmt_record_start(t, ""), PMT_ERROR_INVALID_ARGUMENT);
    ASSERT_EQ(pmt_record_start(t, d.str("a").c_str()), PMT_OK) << pmt_get_last_error();
    EXPECT_EQ(pmt_record_start(t, d.str("b").c_str()), PMT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(pmt_record_stop(t), PMT_OK);
    EXPECT_EQ(pmt_record_start(t, d.str("a").c_str()), PMT_ERROR_IO); // folder holds a session
    pmt_tracker_destroy(t);
}

TEST(PMTrackRecord, RecordedSyntheticSessionReplaysIdentically) {
    TempDir d("recsyn");
    const std::string dir = d.str("rec");
    pmt_config_t cfg;
    pmt_config_default(&cfg);
    std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "synthetic:fps=100,w=64,h=48");
    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(pmt_tracker_start(t), PMT_OK);
    ASSERT_EQ(pmt_record_start(t, dir.c_str()), PMT_OK) << pmt_get_last_error();
    const auto end = std::chrono::steady_clock::now() + 10s;
    while (pmt_tracker_latest_seq(t) < 40 && std::chrono::steady_clock::now() < end)
        std::this_thread::sleep_for(5ms);
    ASSERT_EQ(pmt_record_stop(t), PMT_OK);
    pmt_tracker_stop(t);
    pmt_tracker_destroy(t);

    pmt::SessionReader r;
    ASSERT_TRUE(r.Open(dir));
    EXPECT_EQ(r.status(), "complete");
    const int ds = r.FindStream("depth"), ms = r.FindStream("mono");
    ASSERT_GE(ds, 0);
    ASSERT_GE(ms, 0);
    ASSERT_GE(r.records(ds).size(), 20u);
    EXPECT_EQ(r.records(ds).size(), r.records(ms).size());

    // Every recorded frame equals what the deterministic generator makes for that sequence number.
    pmt::SyntheticOptions so;
    ASSERT_TRUE(pmt::SyntheticOptions::Parse("synthetic:fps=100,w=64,h=48", &so));
    pmt::SyntheticFrameSource gen(so);
    ASSERT_TRUE(gen.Open());
    pmt::Frame g;
    g.Allocate(64, 48);
    std::vector<uint8_t> raw;
    size_t row = 0;
    while (row < r.records(ds).size() && gen.Read(g)) {
        if (g.seq != r.records(ds)[row].seq)
            continue;
        bool ok = false;
        ASSERT_TRUE(r.ReadFrame(ds, row, &raw, &ok));
        EXPECT_TRUE(ok);
        ASSERT_EQ(raw.size(), g.depthMm.size() * 2);
        EXPECT_EQ(0, std::memcmp(raw.data(), g.depthMm.data(), raw.size()));
        ASSERT_TRUE(r.ReadFrame(ms, row, &raw, &ok));
        EXPECT_EQ(raw, g.ir);
        ++row;
    }
    gen.Close();
    EXPECT_EQ(row, r.records(ds).size());

    // And the recording replays through the tracker like any other session.
    pmt_tracker_t* t2 = CreateWithReplay(dir + "?fast");
    ASSERT_NE(t2, nullptr);
    ASSERT_EQ(pmt_tracker_start(t2), PMT_OK) << pmt_get_last_error();
    ASSERT_TRUE(WaitState(t2, 2));
    EXPECT_EQ(static_cast<size_t>(pmt_tracker_latest_seq(t2)), r.records(ds).size());
    pmt_tracker_destroy(t2);
}
