// Behavioural tests for the PMTrack skeleton C API.
#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>

#include "PMTrack/C_API/TrackerAPI.h"

namespace {

pmt_config_t DefaultConfig() {
    pmt_config_t cfg;
    pmt_config_default(&cfg);
    return cfg;
}

} // namespace

TEST(PMTrackVersion, Reports010) {
    int major = -1, minor = -1, patch = -1;
    pmt_get_version(&major, &minor, &patch);
    EXPECT_EQ(major, 0);
    EXPECT_EQ(minor, 1);
    EXPECT_EQ(patch, 0);
}

TEST(PMTrackVersion, NullPointersAreIgnored) {
    int minor = -1;
    pmt_get_version(nullptr, &minor, nullptr);
    EXPECT_EQ(minor, 1);
    pmt_get_version(nullptr, nullptr, nullptr);
}

TEST(PMTrackConfig, DefaultsAreSane) {
    pmt_config_t cfg;
    std::memset(&cfg, 0xAB, sizeof cfg);
    pmt_config_default(&cfg);
    EXPECT_STREQ(cfg.rigProfilePath, "");
    EXPECT_STREQ(cfg.cataloguePath, "");
    EXPECT_STREQ(cfg.replayPath, "");
    EXPECT_STREQ(cfg.oscOutHost, "127.0.0.1");
    EXPECT_EQ(cfg.oscOutPort, 9100);
    pmt_config_default(nullptr);  // must not crash
}

TEST(PMTrackCreate, NullConfigFailsWithLastError) {
    EXPECT_EQ(pmt_tracker_create(nullptr), nullptr);
    EXPECT_NE(std::strstr(pmt_get_last_error(), "cfg is null"), nullptr);
}

TEST(PMTrackCreate, UnterminatedStringFails) {
    pmt_config_t cfg = DefaultConfig();
    std::memset(cfg.rigProfilePath, 'a', sizeof cfg.rigProfilePath);  // no NUL
    EXPECT_EQ(pmt_tracker_create(&cfg), nullptr);
    EXPECT_NE(std::strstr(pmt_get_last_error(), "rigProfilePath"), nullptr);
}

TEST(PMTrackCreate, BadPortFails) {
    pmt_config_t cfg = DefaultConfig();
    cfg.oscOutPort = 70000;
    EXPECT_EQ(pmt_tracker_create(&cfg), nullptr);
    EXPECT_NE(std::strstr(pmt_get_last_error(), "oscOutPort"), nullptr);
    cfg.oscOutPort = -1;
    EXPECT_EQ(pmt_tracker_create(&cfg), nullptr);
    cfg.oscOutPort = 0;  // host still set
    EXPECT_EQ(pmt_tracker_create(&cfg), nullptr);
}

TEST(PMTrackCreate, OscDisabledWithEmptyHostAndPortZero) {
    pmt_config_t cfg = DefaultConfig();
    cfg.oscOutHost[0] = '\0';
    cfg.oscOutPort = 0;
    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    ASSERT_NE(t, nullptr);
    pmt_tracker_destroy(t);
}

TEST(PMTrackCreate, DefaultConfigSucceedsAndDestroyIsClean) {
    pmt_config_t cfg = DefaultConfig();
    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    ASSERT_NE(t, nullptr);
    pmt_tracker_destroy(t);
}

TEST(PMTrackDestroy, NullIsSafe) { pmt_tracker_destroy(nullptr); }

TEST(PMTrackStub, LiveStartWithoutDeviceReportsDeviceErrorAndStopIsIdempotent) {
    pmt_config_t cfg = DefaultConfig();
    // Explicit missing plugin so the result never depends on a plugin or camera being installed.
    std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "%s", "oak:plugin=definitely_not_a_real_plugin_xyz.dll");
    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(pmt_tracker_start(t), PMT_ERROR_DEVICE);
    EXPECT_NE(std::strstr(pmt_get_last_error(), "live device:"), nullptr);
    EXPECT_EQ(pmt_tracker_stop(t), PMT_OK);
    EXPECT_EQ(pmt_tracker_latest_seq(t), 0);
    pmt_tracker_destroy(t);
}

TEST(PMTrackStub, NullHandleIsInvalidHandle) {
    pmt_object_t objs[1];
    int32_t count = 5;
    pmt_stats_t stats;
    EXPECT_EQ(pmt_tracker_start(nullptr), PMT_ERROR_INVALID_HANDLE);
    EXPECT_EQ(pmt_tracker_stop(nullptr), PMT_ERROR_INVALID_HANDLE);
    EXPECT_EQ(pmt_tracker_latest_seq(nullptr), 0);
    EXPECT_EQ(pmt_tracker_get_objects(nullptr, objs, 1, &count, nullptr), PMT_ERROR_INVALID_HANDLE);
    EXPECT_EQ(pmt_tracker_get_stats(nullptr, &stats), PMT_ERROR_INVALID_HANDLE);
}

TEST(PMTrackGetObjects, ValidatesArguments) {
    pmt_config_t cfg = DefaultConfig();
    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    ASSERT_NE(t, nullptr);
    pmt_object_t objs[4];
    int32_t count = 99;
    int64_t seq = 99;

    EXPECT_EQ(pmt_tracker_get_objects(t, objs, 4, nullptr, &seq), PMT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(pmt_tracker_get_objects(t, objs, -1, &count, &seq), PMT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(pmt_tracker_get_objects(t, nullptr, 4, &count, &seq), PMT_ERROR_INVALID_ARGUMENT);

    EXPECT_EQ(pmt_tracker_get_objects(t, objs, 4, &count, &seq), PMT_OK);
    EXPECT_EQ(count, 0);
    EXPECT_EQ(seq, 0);

    count = 99;
    EXPECT_EQ(pmt_tracker_get_objects(t, nullptr, 0, &count, nullptr), PMT_OK);  // capacity 0, no seq
    EXPECT_EQ(count, 0);
    pmt_tracker_destroy(t);
}

TEST(PMTrackGetStats, ValidatesArgumentsAndReturnsZeros) {
    pmt_config_t cfg = DefaultConfig();
    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(pmt_tracker_get_stats(t, nullptr), PMT_ERROR_INVALID_ARGUMENT);

    pmt_stats_t stats;
    std::memset(&stats, 0xFF, sizeof stats);
    ASSERT_EQ(pmt_tracker_get_stats(t, &stats), PMT_OK);
    pmt_stats_t zero;
    std::memset(&zero, 0, sizeof zero);
    EXPECT_EQ(std::memcmp(&stats, &zero, sizeof stats), 0);
    pmt_tracker_destroy(t);
}

TEST(PMTrackLastError, NeverNull) {
    EXPECT_NE(pmt_get_last_error(), nullptr);
}
