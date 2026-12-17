// Lens model, rig profile loader, TableFrame and ReadabilityMap (cards M1-08 / BT-21).
#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>

#include <nlohmann/json.hpp>

#include "PMTrack/C_API/TrackerAPI.h"
#include "PMTrack/Calib/ReadabilityMap.h"
#include "PMTrack/Calib/TableFrame.h"

namespace {

const std::string kRigPath = std::string(PMTRACK_TEST_DATA_DIR) + "/rigs/sim-pooltable-8ft.json";

pmt::RigProfile LoadSyntheticRig() {
    pmt::RigProfile rig;
    const pmt::Result r = pmt::RigProfile::Load(kRigPath, &rig);
    EXPECT_TRUE(r.ok) << r.message;
    return rig;
}

std::string ReadFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// Parses the fixture, applies a mutation, and returns the Parse() result message ("" if ok).
template <class F>
std::string MutatedMessage(F&& mutate) {
    nlohmann::json j = nlohmann::json::parse(ReadFile(kRigPath));
    mutate(j);
    pmt::RigProfile rig;
    const pmt::Result r = pmt::RigProfile::Parse(j.dump(), "mutated.json", &rig);
    return r.ok ? std::string() : r.message;
}

} // namespace

// ---------------------------------------------------------------- Lens

TEST(PMTrackLens, PinholeIsIdentityDistortion) {
    pmt::Lens lens(500, 500, 320, 240, pmt::LensModel::Pinhole);
    const pmt::Vec2 px = lens.Project({0.2, -0.1});
    EXPECT_NEAR(px.x, 420.0, 1e-9);
    EXPECT_NEAR(px.y, 190.0, 1e-9);
}

TEST(PMTrackLens, UndistortRoundTripRational14) {
    const pmt::RigProfile rig = LoadSyntheticRig();
    for (const auto& cam : rig.cameras) {
        double maxErr = 0.0;
        int tested = 0;
        for (double nx = -1.0; nx <= 1.0; nx += 0.1) {
            for (double ny = -0.7; ny <= 0.7; ny += 0.1) {
                const pmt::Vec2 px = cam.lens.Project({nx, ny});
                pmt::Vec2 back;
                ASSERT_TRUE(cam.lens.Undistort(px, &back))
                    << cam.name << " n=(" << nx << "," << ny << ")";
                maxErr = std::max(maxErr, std::hypot(back.x - nx, back.y - ny));
                ++tested;
            }
        }
        EXPECT_LT(maxErr * cam.lens.fx(), 1e-6) << cam.name << " over " << tested << " points (px)";
    }
}

TEST(PMTrackLens, Opencv5IgnoresHigherTerms) {
    const double d[8] = {0.1, 0.01, 0.001, -0.001, 0.0, 5.0, 5.0, 5.0};
    pmt::Lens five(500, 500, 0, 0, pmt::LensModel::Opencv5, d, 8);
    EXPECT_EQ(five.coeff(5), 0.0);
    pmt::Vec2 px = five.Project({0.3, 0.2});
    pmt::Vec2 back;
    ASSERT_TRUE(five.Undistort(px, &back));
    EXPECT_NEAR(back.x, 0.3, 1e-9);
    EXPECT_NEAR(back.y, 0.2, 1e-9);
}

// ---------------------------------------------------------------- RigProfile

TEST(PMTrackRig, LoadsSyntheticProfile) {
    const pmt::RigProfile rig = LoadSyntheticRig();
    EXPECT_EQ(rig.rigId, "sim-pooltable-8ft");
    EXPECT_TRUE(rig.synthetic);
    EXPECT_EQ(rig.cameras.size(), 2u);
    EXPECT_NEAR(rig.tableWidthMm, 2235.0, 1e-9);
    EXPECT_EQ(rig.projectors.size(), 1u);
    EXPECT_EQ(rig.playArea.size(), 4u);
    EXPECT_NEAR(rig.readabilityCellMm, 10.0, 1e-9);
    EXPECT_NEAR(rig.readabilityPxNeeded, 24.0, 1e-9);
    ASSERT_NE(rig.PrimaryCamera(), nullptr);
    EXPECT_EQ(rig.PrimaryCamera()->name, "CAM_B");
}

TEST(PMTrackRig, MissingFileReportsPath) {
    pmt::RigProfile rig;
    const pmt::Result r = pmt::RigProfile::Load("does/not/exist.json", &rig);
    EXPECT_FALSE(r.ok);
    EXPECT_NE(r.message.find("does/not/exist.json"), std::string::npos);
}

TEST(PMTrackRig, InvalidJsonReported) {
    pmt::RigProfile rig;
    const pmt::Result r = pmt::RigProfile::Parse("{ not json", "bad.json", &rig);
    EXPECT_FALSE(r.ok);
    EXPECT_NE(r.message.find("bad.json"), std::string::npos);
    EXPECT_NE(r.message.find("invalid JSON"), std::string::npos);
}

TEST(PMTrackRig, ErrorsNameFileAndField) {
    EXPECT_NE(MutatedMessage([](auto& j) { j.erase("rigId"); }).find("mutated.json: rigId"),
              std::string::npos);
    EXPECT_NE(MutatedMessage([](auto& j) { j["schema"] = "pmartgen.rig/9"; }).find("schema"),
              std::string::npos);
    EXPECT_NE(MutatedMessage([](auto& j) { j["rigId"] = "Bad Id"; }).find("rigId"),
              std::string::npos);
    EXPECT_NE(MutatedMessage([](auto& j) {
                  j["table"]["playSurfaceMm"] = {0, 100};
              }).find("table.playSurfaceMm"),
              std::string::npos);
    EXPECT_NE(
        MutatedMessage([](auto& j) { j["cameras"]["CAM_A"].erase("K"); }).find("cameras.CAM_A.K"),
        std::string::npos);
    EXPECT_NE(MutatedMessage([](auto& j) {
                  j["cameras"]["CAM_A"]["K"] = {{1, 2}, {3, 4}};
              }).find("cameras.CAM_A.K"),
              std::string::npos);
    EXPECT_NE(MutatedMessage([](auto& j) {
                  j["cameras"]["CAM_A"]["model"] = "fisheye";
              }).find("cameras.CAM_A.model"),
              std::string::npos);
    EXPECT_NE(MutatedMessage([](auto& j) {
                  j["cameras"]["CAM_B"]["size"] = {0, 800};
              }).find("cameras.CAM_B.size[0]"),
              std::string::npos);
    EXPECT_NE(MutatedMessage([](auto& j) {
                  j["cameras"]["CAM_A"]["dist"][2] = "x";
              }).find("cameras.CAM_A.dist[2]"),
              std::string::npos);
    EXPECT_NE(MutatedMessage([](auto& j) {
                  j["cameras"]["CAM_A"]["T_cam_table"][0][0] = 2.0;
              }).find("rigid"),
              std::string::npos);
    EXPECT_NE(MutatedMessage([](auto& j) {
                  j["projectors"] = nlohmann::json::array();
              }).find("projectors"),
              std::string::npos);
    EXPECT_NE(MutatedMessage([](auto& j) {
                  j["projectors"][0].erase("T_proj_table");
              }).find("projectors[0].T_proj_table"),
              std::string::npos);
    EXPECT_NE(MutatedMessage([](auto& j) { j["playArea"] = {{0, 0}, {1, 1}}; }).find("playArea"),
              std::string::npos);
    EXPECT_EQ(MutatedMessage([](auto&) {}), "");
}

// ---------------------------------------------------------------- TableFrame

TEST(PMTrackTableFrame, RoundTripPixelTablePixel) {
    const pmt::RigProfile rig = LoadSyntheticRig();
    for (const auto& cam : rig.cameras) {
        pmt::TableFrame frame;
        ASSERT_TRUE(pmt::TableFrame::Create(cam, &frame).ok);
        double maxPx = 0.0;
        int n = 0;
        for (double px = 100; px < 1200; px += 100) {
            for (double py = 80; py < 760; py += 80) {
                pmt::Vec2 mm, back;
                if (!frame.PixelToTable({px, py}, 0.0, &mm))
                    continue;
                ASSERT_TRUE(frame.TableToPixel(mm.x, mm.y, 0.0, &back));
                maxPx = std::max(maxPx, std::hypot(back.x - px, back.y - py));
                ++n;
            }
        }
        EXPECT_GT(n, 50) << cam.name;
        EXPECT_LT(maxPx, 0.01) << cam.name << " px round trip";
    }
}

TEST(PMTrackTableFrame, RoundTripTablePixelTableMm) {
    const pmt::RigProfile rig = LoadSyntheticRig();
    pmt::TableFrame frame;
    ASSERT_TRUE(pmt::TableFrame::Create(*rig.PrimaryCamera(), &frame).ok);
    double maxMm = 0.0;
    for (double x = -1000; x <= 1000; x += 125) {
        for (double y = -500; y <= 500; y += 125) {
            pmt::Vec2 px, back;
            ASSERT_TRUE(frame.TableToPixel(x, y, 0.0, &px));
            ASSERT_TRUE(frame.PixelToTable(px, 0.0, &back));
            maxMm = std::max(maxMm, std::hypot(back.x - x, back.y - y));
        }
    }
    EXPECT_LT(maxMm, 0.01);
}

TEST(PMTrackTableFrame, ObjectPlaneHeightRoundTrip) {
    const pmt::RigProfile rig = LoadSyntheticRig();
    pmt::TableFrame frame;
    ASSERT_TRUE(pmt::TableFrame::Create(*rig.PrimaryCamera(), &frame).ok);
    pmt::Vec2 px, back;
    ASSERT_TRUE(frame.TableToPixel(300.0, -200.0, 45.0, &px));
    ASSERT_TRUE(frame.PixelToTable(px, 45.0, &back));
    EXPECT_NEAR(back.x, 300.0, 0.01);
    EXPECT_NEAR(back.y, -200.0, 0.01);
}

TEST(PMTrackTableFrame, CentreMapsNearPrincipalPointAndCameraIsAbove) {
    const pmt::RigProfile rig = LoadSyntheticRig();
    const pmt::CameraRig& cam = *rig.PrimaryCamera();
    pmt::TableFrame frame;
    ASSERT_TRUE(pmt::TableFrame::Create(cam, &frame).ok);
    EXPECT_NEAR(frame.cameraPosition().z, 1200.0, 1e-6);
    pmt::Vec2 px;
    ASSERT_TRUE(frame.TableToPixel(0, 0, 0, &px));
    EXPECT_NEAR(px.x, cam.lens.cx(), 1e-6);
    EXPECT_NEAR(px.y, cam.lens.cy(), 1e-6);
}

TEST(PMTrackTableFrame, TableCornersLandInImage) {
    const pmt::RigProfile rig = LoadSyntheticRig();
    for (const auto& cam : rig.cameras) {
        pmt::TableFrame frame;
        ASSERT_TRUE(pmt::TableFrame::Create(cam, &frame).ok);
        for (const pmt::Vec2& c : rig.playArea) {
            pmt::Vec2 px;
            ASSERT_TRUE(frame.TableToPixel(c.x, c.y, 0.0, &px)) << cam.name;
            EXPECT_TRUE(frame.InImage(px)) << cam.name << " corner (" << c.x << "," << c.y
                                           << ") -> (" << px.x << "," << px.y << ")";
        }
    }
}

TEST(PMTrackTableFrame, MissingTransformFails) {
    pmt::CameraRig cam;
    cam.name = "X";
    pmt::TableFrame frame;
    const pmt::Result r = pmt::TableFrame::Create(cam, &frame);
    EXPECT_FALSE(r.ok);
    EXPECT_NE(r.message.find("T_cam_table"), std::string::npos);
}

// ---------------------------------------------------------------- ReadabilityMap

TEST(PMTrackReadability, SyntheticRigCentreAndEdges) {
    const pmt::RigProfile rig = LoadSyntheticRig();
    pmt::TableFrame frame;
    ASSERT_TRUE(pmt::TableFrame::Create(*rig.PrimaryCamera(), &frame).ok);
    pmt::ReadabilityMap map;
    ASSERT_TRUE(pmt::ReadabilityMap::Build(frame, rig, &map).ok);
    EXPECT_EQ(map.cols(), 224);
    EXPECT_EQ(map.rows(), 112);

    const float centre = map.MinGlyphMmAt(0, 0);
    const float longEdge = map.MinGlyphMmAt(0, 540);   // middle of a long rail
    const float shortEdge = map.MinGlyphMmAt(1100, 0); // middle of a short rail
    const float corner = map.MinGlyphMmAt(1100, 540);
    std::printf("[readability] CAM %s  centre=%.1f mm  longEdge=%.1f mm  shortEdge=%.1f mm  "
                "corner=%.1f mm\n",
                "primary", centre, longEdge, shortEdge, corner);
    // doc 01 section 4.4: ~50 mm at the very centre (+-15 %).
    EXPECT_NEAR(centre, 50.0f, 50.0f * 0.15f);
    EXPECT_TRUE(std::isfinite(corner));
    EXPECT_GT(corner, centre);
    EXPECT_GT(longEdge, centre);
    EXPECT_LT(longEdge, shortEdge);

    // Fraction readable grows with glyph size and is monotonic.
    EXPECT_LT(map.ReadableFraction(55), map.ReadableFraction(70));
    EXPECT_LE(map.ReadableFraction(70), map.ReadableFraction(100));
    EXPECT_TRUE(std::isinf(map.MmPerPxAt(5000, 0))); // outside the table: infinity, no crash
}

// ---------------------------------------------------------------- C API wiring

TEST(PMTrackRigWiring, CreateLoadsProfileAndReloadWorks) {
    pmt_config_t cfg;
    pmt_config_default(&cfg);
    std::snprintf(cfg.rigProfilePath, sizeof cfg.rigProfilePath, "%s", kRigPath.c_str());
    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    ASSERT_NE(t, nullptr) << pmt_get_last_error();
    EXPECT_EQ(pmt_tracker_reload_rig(t), PMT_OK);
    pmt_tracker_destroy(t);
}

TEST(PMTrackRigWiring, BadProfileFailsCreateWithMessage) {
    const std::string bad = std::string(PMTRACK_TEST_DATA_DIR) +
                            "/catalog_bad_schema/card.fuel/object.json"; // wrong kind of file
    pmt_config_t cfg;
    pmt_config_default(&cfg);
    std::snprintf(cfg.rigProfilePath, sizeof cfg.rigProfilePath, "%s", bad.c_str());
    EXPECT_EQ(pmt_tracker_create(&cfg), nullptr);
    EXPECT_NE(std::strstr(pmt_get_last_error(), "object.json"), nullptr);
    std::snprintf(cfg.rigProfilePath, sizeof cfg.rigProfilePath, "%s", "missing_rig.json");
    EXPECT_EQ(pmt_tracker_create(&cfg), nullptr);
    EXPECT_NE(std::strstr(pmt_get_last_error(), "missing_rig.json"), nullptr);
}

TEST(PMTrackRigWiring, ReloadWithoutProfileIsCalibrationError) {
    pmt_config_t cfg;
    pmt_config_default(&cfg);
    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(pmt_tracker_reload_rig(t), PMT_ERROR_CALIBRATION);
    EXPECT_EQ(pmt_tracker_reload_rig(nullptr), PMT_ERROR_INVALID_HANDLE);
    pmt_tracker_destroy(t);
}

TEST(PMTrackRigWiring, FailedReloadKeepsTracker) {
    // Copy the fixture to a temp file, create, then corrupt the file: reload fails, tracker
    // survives.
    const std::string tmp = std::string(PMTRACK_TEST_DATA_DIR) + "/rigs/_reload_tmp.json";
    {
        std::ofstream out(tmp, std::ios::binary);
        out << ReadFile(kRigPath);
    }
    pmt_config_t cfg;
    pmt_config_default(&cfg);
    std::snprintf(cfg.rigProfilePath, sizeof cfg.rigProfilePath, "%s", tmp.c_str());
    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    ASSERT_NE(t, nullptr);
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << "{\"schema\": \"pmartgen.rig/1\"}";
    }
    EXPECT_EQ(pmt_tracker_reload_rig(t), PMT_ERROR_CALIBRATION);
    EXPECT_NE(std::strstr(pmt_get_last_error(), "rigId"), nullptr);
    pmt_tracker_destroy(t);
    std::remove(tmp.c_str());
}
