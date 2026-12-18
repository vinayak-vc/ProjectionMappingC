// C6 health check (M2-13): corner-marker drift against rig.table.cornerMarkersMm, through the C API.
#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <thread>

#include <fstream>
#include <nlohmann/json.hpp>

#include "PMTrack/C_API/TrackerAPI.h"
#include "PMTrack/Calib/RigProfile.h"
#include "synthetic/Scenario.h"

using pmt_test::Scenario;
using pmt_test::World;

namespace {

// Sessions are written once per scenario (rendering is the expensive part) into a temp folder.
struct TempDir {
    std::filesystem::path path;
    explicit TempDir(const char* tag) {
        path = std::filesystem::temp_directory_path() /
               (std::string("pmtrack_health_") + tag + "_" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

// Corner markers 46..49 at the rig's expected positions plus (dx, dy).
void AddCorners(Scenario& s, double dx, double dy, int count = 4) {
    const auto rig = World::Get().rig;
    const auto& e = rig->profile.cornerMarkersMm;
    for (int i = 0; i < count && i < static_cast<int>(e.size()); ++i)
        s.AddCard(46 + i, e[static_cast<size_t>(i)].x + dx, e[static_cast<size_t>(i)].y + dy, 10.0 * i);
}

pmt_tracker_t* ReplayTracker(const std::string& dir, const std::string& rig) {
    pmt_config_t cfg;
    pmt_config_default(&cfg);
    std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "%s?fast", dir.c_str());
    std::snprintf(cfg.rigProfilePath, sizeof cfg.rigProfilePath, "%s", rig.c_str());
    std::snprintf(cfg.cataloguePath, sizeof cfg.cataloguePath, "%s", World::Get().catalogPath().c_str());
    return pmt_tracker_create(&cfg);
}

bool WaitFinished(pmt_tracker_t* t) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(120);
    pmt_stats_t st{};
    while (std::chrono::steady_clock::now() < end) {
        pmt_tracker_get_stats(t, &st);
        if (st.deviceState == 2)
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

} // namespace

TEST(PMTrackHealth, RigProfileParsesCornerMarkers) {
    const auto& e = World::Get().rig->profile.cornerMarkersMm;
    ASSERT_EQ(e.size(), 4u);
    EXPECT_DOUBLE_EQ(e[0].x, -900);
    EXPECT_DOUBLE_EQ(e[3].y, 400);
    // Five markers is out of range (only ids 46..49 exist): the error names the field.
    nlohmann::json j;
    {
        std::ifstream in(World::Get().rigPath());
        in >> j;
    }
    j["table"]["cornerMarkersMm"].push_back({0, 0});
    pmt::RigProfile bad;
    const pmt::Result r = pmt::RigProfile::Parse(j.dump(), "inline", &bad);
    ASSERT_FALSE(r);
    EXPECT_NE(r.message.find("table.cornerMarkersMm"), std::string::npos) << r.message;
}

TEST(PMTrackHealth, MarkersAtExpectedPositionsGiveNoDrift) {
    Scenario s(World::Get());
    AddCorners(s, 0, 0);
    TempDir d("ok");
    s.WriteSession(d.path.string(), 24, 1);
    pmt_tracker_t* t = ReplayTracker(d.path.string(), World::Get().rigPath());
    ASSERT_NE(t, nullptr) << pmt_get_last_error();
    ASSERT_EQ(pmt_tracker_start(t), PMT_OK) << pmt_get_last_error();
    ASSERT_TRUE(WaitFinished(t));
    float drift = 99;
    ASSERT_EQ(pmt_calib_health_check(t, &drift), PMT_OK) << pmt_get_last_error();
    EXPECT_NEAR(drift, 0.0f, 0.5f);
    pmt_stats_ex_t ex{};
    ASSERT_EQ(pmt_tracker_get_stats_ex(t, &ex), PMT_OK);
    EXPECT_EQ(ex.flags & PMT_STATS_FLAG_CALIB_DRIFT, 0);
    EXPECT_EQ(ex.reserved, ex.flags);
    // Corner markers are never objects.
    pmt_object_t objs[8];
    int32_t n = -1;
    ASSERT_EQ(pmt_tracker_get_objects(t, objs, 8, &n, nullptr), PMT_OK);
    EXPECT_EQ(n, 0);
    pmt_tracker_destroy(t);
}

TEST(PMTrackHealth, MarkersShifted5mmAreDetectedAndFlagged) {
    Scenario s(World::Get());
    AddCorners(s, 5.0, 0.0); // the whole table frame moved 5 mm along X relative to the profile
    TempDir d("shift");
    s.WriteSession(d.path.string(), 24, 1);
    pmt_tracker_t* t = ReplayTracker(d.path.string(), World::Get().rigPath());
    ASSERT_NE(t, nullptr) << pmt_get_last_error();
    ASSERT_EQ(pmt_tracker_start(t), PMT_OK);
    ASSERT_TRUE(WaitFinished(t));
    // The automatic evaluation already flagged it, before anyone calls the health check.
    pmt_stats_ex_t ex{};
    ASSERT_EQ(pmt_tracker_get_stats_ex(t, &ex), PMT_OK);
    EXPECT_NE(ex.flags & PMT_STATS_FLAG_CALIB_DRIFT, 0);
    float drift = 0;
    ASSERT_EQ(pmt_calib_health_check(t, &drift), PMT_OK) << pmt_get_last_error();
    EXPECT_NEAR(drift, 5.0f, 0.5f);
    pmt_tracker_destroy(t);
}

TEST(PMTrackHealth, OneMarkerSeenIsEnoughAndErrorsAreReported) {
    float drift = 0;
    // Null handle / null out.
    EXPECT_EQ(pmt_calib_health_check(nullptr, &drift), PMT_ERROR_INVALID_HANDLE);
    Scenario s(World::Get());
    AddCorners(s, 0, 3.0, 1); // only marker 46, 3 mm off
    TempDir d("one");
    s.WriteSession(d.path.string(), 12, 1);
    pmt_tracker_t* t = ReplayTracker(d.path.string(), World::Get().rigPath());
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(pmt_calib_health_check(t, nullptr), PMT_ERROR_INVALID_ARGUMENT);
    // Not started: no marker seen yet.
    EXPECT_EQ(pmt_calib_health_check(t, &drift), PMT_ERROR_DEVICE);
    EXPECT_FLOAT_EQ(drift, -1.0f);
    ASSERT_EQ(pmt_tracker_start(t), PMT_OK);
    ASSERT_TRUE(WaitFinished(t));
    ASSERT_EQ(pmt_calib_health_check(t, &drift), PMT_OK);
    EXPECT_NEAR(drift, 3.0f, 0.5f);
    pmt_tracker_destroy(t);
}

TEST(PMTrackHealth, ProfileWithoutExpectedPositionsIsACalibrationError) {
    // Same rig minus table.cornerMarkersMm.
    nlohmann::json j;
    {
        std::ifstream in(World::Get().rigPath());
        in >> j;
    }
    j["table"].erase("cornerMarkersMm");
    TempDir d("norig");
    std::filesystem::create_directories(d.path);
    const std::string rigPath = (d.path / "rig.json").string();
    {
        std::ofstream out(rigPath);
        out << j.dump();
    }
    Scenario s(World::Get());
    AddCorners(s, 0, 0, 1);
    s.WriteSession((d.path / "s").string(), 8, 1);
    pmt_tracker_t* t = ReplayTracker((d.path / "s").string(), rigPath);
    ASSERT_NE(t, nullptr) << pmt_get_last_error();
    ASSERT_EQ(pmt_tracker_start(t), PMT_OK);
    ASSERT_TRUE(WaitFinished(t));
    float drift = 0;
    EXPECT_EQ(pmt_calib_health_check(t, &drift), PMT_ERROR_CALIBRATION);
    EXPECT_NE(std::strstr(pmt_get_last_error(), "cornerMarkersMm"), nullptr);
    pmt_tracker_destroy(t);
}
