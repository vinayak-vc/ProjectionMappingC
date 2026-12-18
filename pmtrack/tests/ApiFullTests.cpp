// Full C API (M2-10): objects, stats, debug images, rig reload, recording, latest_seq on a real replay.
#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <thread>

#include "PMTrack/C_API/TrackerAPI.h"
#include "synthetic/Scenario.h"

using pmt_test::Scenario;
using pmt_test::World;

namespace {

struct TempDir {
    std::filesystem::path path;
    explicit TempDir(const char* tag) {
        path = std::filesystem::temp_directory_path() /
               (std::string("pmtrack_apifull_") + tag + "_" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

pmt_tracker_t* MakeTracker(const std::string& replay, const std::string& rig, bool catalogue = true) {
    pmt_config_t cfg;
    pmt_config_default(&cfg);
    std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "%s", replay.c_str());
    std::snprintf(cfg.rigProfilePath, sizeof cfg.rigProfilePath, "%s", rig.c_str());
    if (catalogue)
        std::snprintf(cfg.cataloguePath, sizeof cfg.cataloguePath, "%s", World::Get().catalogPath().c_str());
    return pmt_tracker_create(&cfg);
}

bool WaitState(pmt_tracker_t* t, int state, int seconds = 120) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    pmt_stats_t st{};
    while (std::chrono::steady_clock::now() < end) {
        pmt_tracker_get_stats(t, &st);
        if (st.deviceState == state)
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

// A card (glyph 30) and a book that stay put, plus corner marker 46 at its expected place.
void BuildScene(Scenario& s) {
    s.AddCard(30, -300, 100, 20);
    s.AddBook(250, -150, 15);
    const auto& e = World::Get().rig->profile.cornerMarkersMm;
    s.AddCard(46, e[0].x, e[0].y, 0);
}

} // namespace

TEST(PMTrackApiFull, ObjectsStatsAndImagesFromAReplay) {
    Scenario s(World::Get());
    BuildScene(s);
    TempDir d("obj");
    s.WriteSession((d.path / "s").string(), 30, 1);
    pmt_tracker_t* t = MakeTracker((d.path / "s").string() + "?fast", World::Get().rigPath());
    ASSERT_NE(t, nullptr) << pmt_get_last_error();
    EXPECT_EQ(pmt_tracker_latest_seq(t), 0);
    ASSERT_EQ(pmt_tracker_start(t), PMT_OK) << pmt_get_last_error();
    ASSERT_TRUE(WaitState(t, 2));

    // Objects: the real tracked card and book, not the placeholder boxes.
    pmt_object_t objs[16];
    int32_t n = 0;
    int64_t seq = 0;
    ASSERT_EQ(pmt_tracker_get_objects(t, objs, 16, &n, &seq), PMT_OK);
    ASSERT_EQ(n, 2) << "card + book expected (the corner marker is never an object)";
    EXPECT_EQ(seq, pmt_tracker_latest_seq(t));
    EXPECT_GE(seq, 30);
    const pmt_object_t* card = nullptr;
    const pmt_object_t* book = nullptr;
    for (int i = 0; i < n; ++i)
        (objs[i].cls == PMT_CLASS_CARD ? card : book) = &objs[i];
    ASSERT_TRUE(card && book);
    EXPECT_EQ(objs[0].cls == PMT_CLASS_CARD ? objs[1].cls : objs[0].cls, PMT_CLASS_BOOK);
    EXPECT_STREQ(card->typeId, World::Get().catalog.FindGlyph(30)->typeId.c_str());
    EXPECT_NEAR(card->x_mm, -300, 1.0);
    EXPECT_NEAR(card->y_mm, 100, 1.0);
    EXPECT_NEAR(book->x_mm, 250, 3.0);
    EXPECT_EQ(card->state, PMT_STATE_PLACED);
    EXPECT_GT(card->deviceTimestampUs, 0);
    // Capacity smaller than the snapshot: copies what fits, reports the count written.
    int32_t one = 0;
    ASSERT_EQ(pmt_tracker_get_objects(t, objs, 1, &one, nullptr), PMT_OK);
    EXPECT_EQ(one, 1);
    // A capacity-0 query is a valid "how many" probe path (count written = 0).
    int32_t zero = -1;
    ASSERT_EQ(pmt_tracker_get_objects(t, nullptr, 0, &zero, nullptr), PMT_OK);
    EXPECT_EQ(zero, 0);

    pmt_stats_t st{};
    ASSERT_EQ(pmt_tracker_get_stats(t, &st), PMT_OK);
    EXPECT_EQ(st.seq, seq);
    EXPECT_GT(st.perceptionMs, 0.0f);
    pmt_stats_ex_t ex{};
    ASSERT_EQ(pmt_tracker_get_stats_ex(t, &ex), PMT_OK);
    EXPECT_EQ(ex.base.seq, seq);
    EXPECT_EQ(ex.objectCount, 2);
    EXPECT_GE(ex.perceptionP95Ms, ex.perceptionP50Ms);
    EXPECT_GE(ex.latencyP95Ms, ex.latencyP50Ms);
    // Drift is not flagged on this replay. The load flags (low depth, overload) depend on the machine, e.g. a busy CI
    // box can legitimately exceed the perception budget, so only the known bits are checked.
    EXPECT_EQ(ex.flags & PMT_STATS_FLAG_CALIB_DRIFT, 0);
    EXPECT_EQ(ex.flags & ~(PMT_STATS_FLAG_CALIB_DRIFT | PMT_STATS_FLAG_LOW_DEPTH | PMT_STATS_FLAG_OVERLOAD), 0);

    // Debug images.
    int32_t w = 0, h = 0;
    ASSERT_EQ(pmt_tracker_copy_debug_image(t, PMT_IMAGE_IR, nullptr, 0, &w, &h), PMT_OK); // size query
    EXPECT_EQ(w, World::Get().rig->frame.width());
    EXPECT_EQ(h, World::Get().rig->frame.height());
    std::vector<uint8_t> ir(static_cast<size_t>(w) * static_cast<size_t>(h));
    ASSERT_EQ(pmt_tracker_copy_debug_image(t, PMT_IMAGE_IR, ir.data(), ir.size(), &w, &h), PMT_OK);
    size_t nonzero = 0;
    for (uint8_t v : ir)
        nonzero += v != 0;
    EXPECT_GT(nonzero, ir.size() / 10);
    EXPECT_EQ(pmt_tracker_copy_debug_image(t, PMT_IMAGE_IR, ir.data(), ir.size() - 1, &w, &h), PMT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(w, World::Get().rig->frame.width()); // size still reported so the caller can resize
    int32_t hw = 0, hh = 0;
    ASSERT_EQ(pmt_tracker_copy_debug_image(t, PMT_IMAGE_HEIGHT, nullptr, 0, &hw, &hh), PMT_OK);
    EXPECT_GT(hw, 0);
    EXPECT_GT(hh, 0);
    std::vector<uint8_t> height(static_cast<size_t>(hw) * static_cast<size_t>(hh));
    ASSERT_EQ(pmt_tracker_copy_debug_image(t, PMT_IMAGE_HEIGHT, height.data(), height.size(), &hw, &hh), PMT_OK);
    EXPECT_GT(*std::max_element(height.begin(), height.end()), 0); // the book shows up
    ASSERT_EQ(pmt_tracker_copy_debug_image(t, PMT_IMAGE_DEPTH, nullptr, 0, &w, &h), PMT_OK);
    EXPECT_EQ(pmt_tracker_copy_debug_image(t, PMT_IMAGE_COLOUR, nullptr, 0, &w, &h), PMT_ERROR_DEVICE);
    EXPECT_EQ(pmt_tracker_copy_debug_image(t, 42, nullptr, 0, &w, &h), PMT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(pmt_tracker_copy_debug_image(t, PMT_IMAGE_IR, nullptr, 0, nullptr, &h), PMT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(pmt_tracker_copy_debug_image(nullptr, PMT_IMAGE_IR, nullptr, 0, &w, &h), PMT_ERROR_INVALID_HANDLE);

    // Stop publishes an empty snapshot with a higher seq; stats say stopped.
    ASSERT_EQ(pmt_tracker_stop(t), PMT_OK);
    EXPECT_GT(pmt_tracker_latest_seq(t), seq);
    ASSERT_EQ(pmt_tracker_get_objects(t, objs, 16, &n, nullptr), PMT_OK);
    EXPECT_EQ(n, 0);
    ASSERT_EQ(pmt_tracker_get_stats(t, &st), PMT_OK);
    EXPECT_EQ(st.deviceState, 0);
    pmt_tracker_destroy(t);
}

TEST(PMTrackApiFull, ReloadRigKeepsTheOldProfileWhenTheNewFileIsBad) {
    TempDir d("reload");
    const std::string rig = (d.path / "rig.json").string();
    std::filesystem::copy_file(World::Get().rigPath(), rig);
    Scenario s(World::Get());
    BuildScene(s);
    s.WriteSession((d.path / "s").string(), 12, 1);
    pmt_tracker_t* t = MakeTracker((d.path / "s").string() + "?fast", rig);
    ASSERT_NE(t, nullptr) << pmt_get_last_error();
    EXPECT_EQ(pmt_tracker_reload_rig(nullptr), PMT_ERROR_INVALID_HANDLE);
    ASSERT_EQ(pmt_tracker_reload_rig(t), PMT_OK) << pmt_get_last_error();

    { std::ofstream(rig, std::ios::trunc) << "{ this is not json"; }
    EXPECT_EQ(pmt_tracker_reload_rig(t), PMT_ERROR_CALIBRATION);
    EXPECT_NE(std::strstr(pmt_get_last_error(), "rig.json"), nullptr) << pmt_get_last_error();
    // The previous profile still drives the pipeline.
    ASSERT_EQ(pmt_tracker_start(t), PMT_OK) << pmt_get_last_error();
    ASSERT_TRUE(WaitState(t, 2));
    float drift = -1;
    EXPECT_EQ(pmt_calib_health_check(t, &drift), PMT_OK) << pmt_get_last_error();
    pmt_object_t o[4];
    int32_t n = 0;
    ASSERT_EQ(pmt_tracker_get_objects(t, o, 4, &n, nullptr), PMT_OK);
    EXPECT_EQ(n, 2);

    // A repaired file loads again.
    std::filesystem::copy_file(World::Get().rigPath(), rig, std::filesystem::copy_options::overwrite_existing);
    EXPECT_EQ(pmt_tracker_reload_rig(t), PMT_OK);
    pmt_tracker_destroy(t);

    // No rig configured at all.
    pmt_tracker_t* bare = MakeTracker("synthetic:", "", false);
    ASSERT_NE(bare, nullptr);
    EXPECT_EQ(pmt_tracker_reload_rig(bare), PMT_ERROR_CALIBRATION);
    pmt_tracker_destroy(bare);
}

TEST(PMTrackApiFull, RecordStartStopProducesAReplayableSession) {
    TempDir d("rec");
    pmt_tracker_t* t = MakeTracker("synthetic:fps=60,w=64,h=48", "", false);
    ASSERT_NE(t, nullptr);
    const std::string out = (d.path / "rec").string();
    EXPECT_EQ(pmt_record_start(t, out.c_str()), PMT_ERROR_DEVICE); // not started
    EXPECT_EQ(pmt_record_start(nullptr, out.c_str()), PMT_ERROR_INVALID_HANDLE);
    ASSERT_EQ(pmt_tracker_start(t), PMT_OK);
    EXPECT_EQ(pmt_record_start(t, nullptr), PMT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(pmt_record_start(t, ""), PMT_ERROR_INVALID_ARGUMENT);
    ASSERT_EQ(pmt_record_start(t, out.c_str()), PMT_OK) << pmt_get_last_error();
    EXPECT_EQ(pmt_record_start(t, (d.path / "rec2").string().c_str()), PMT_ERROR_INVALID_ARGUMENT); // already active
    const int64_t s0 = pmt_tracker_latest_seq(t);
    while (pmt_tracker_latest_seq(t) < s0 + 20)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    ASSERT_EQ(pmt_record_stop(t), PMT_OK);
    EXPECT_EQ(pmt_record_stop(t), PMT_OK); // none active: fine
    EXPECT_EQ(pmt_record_stop(nullptr), PMT_ERROR_INVALID_HANDLE);
    ASSERT_EQ(pmt_tracker_stop(t), PMT_OK);
    pmt_tracker_destroy(t);
    ASSERT_TRUE(std::filesystem::exists(d.path / "rec" / "index.json"));

    // The recording replays (fast, lossless) to the end.
    pmt_tracker_t* r = MakeTracker(out + "?fast", "", false);
    ASSERT_NE(r, nullptr);
    ASSERT_EQ(pmt_tracker_start(r), PMT_OK) << pmt_get_last_error();
    ASSERT_TRUE(WaitState(r, 2));
    EXPECT_GE(pmt_tracker_latest_seq(r), 15);
    pmt_tracker_destroy(r);
    // Recording into a folder that already holds a session is refused.
    pmt_tracker_t* t2 = MakeTracker("synthetic:fps=60,w=64,h=48", "", false);
    ASSERT_EQ(pmt_tracker_start(t2), PMT_OK);
    EXPECT_EQ(pmt_record_start(t2, out.c_str()), PMT_ERROR_IO);
    pmt_tracker_destroy(t2);
}
