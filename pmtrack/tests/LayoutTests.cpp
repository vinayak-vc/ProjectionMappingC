// ABI layout pins. C# P/Invoke structs (com.viitorx.pmtrack) mirror these byte for byte; if a
// number here changes, the managed side must change in the same commit.
#include <gtest/gtest.h>

#include <cstddef>
#include <type_traits>

#include "PMTrack/C_API/Types.h"

static_assert(sizeof(pmt_status_t) == 4 && sizeof(pmt_class_t) == 4 && sizeof(pmt_state_t) == 4,
              "enums must be 32-bit");
static_assert(std::is_standard_layout_v<pmt_object_t> && std::is_trivial_v<pmt_object_t>);
static_assert(std::is_standard_layout_v<pmt_stats_t> && std::is_trivial_v<pmt_stats_t>);
static_assert(std::is_standard_layout_v<pmt_config_t> && std::is_trivial_v<pmt_config_t>);
static_assert(std::is_standard_layout_v<pmt_stats_ex_t> && std::is_trivial_v<pmt_stats_ex_t>);
static_assert(sizeof(pmt_image_t) == 4, "enums must be 32-bit");

TEST(PMTrackLayout, Object) {
    EXPECT_EQ(sizeof(pmt_object_t), 88u);
    EXPECT_EQ(alignof(pmt_object_t), 8u);
    EXPECT_EQ(offsetof(pmt_object_t, trackId), 0u);
    EXPECT_EQ(offsetof(pmt_object_t, typeId), 4u);
    EXPECT_EQ(offsetof(pmt_object_t, instanceId), 36u);
    EXPECT_EQ(offsetof(pmt_object_t, team), 40u);
    EXPECT_EQ(offsetof(pmt_object_t, cls), 44u);
    EXPECT_EQ(offsetof(pmt_object_t, state), 48u);
    EXPECT_EQ(offsetof(pmt_object_t, x_mm), 52u);
    EXPECT_EQ(offsetof(pmt_object_t, y_mm), 56u);
    EXPECT_EQ(offsetof(pmt_object_t, theta_deg), 60u);
    EXPECT_EQ(offsetof(pmt_object_t, vx_mm_s), 64u);
    EXPECT_EQ(offsetof(pmt_object_t, vy_mm_s), 68u);
    EXPECT_EQ(offsetof(pmt_object_t, confidence), 72u);
    EXPECT_EQ(offsetof(pmt_object_t, deviceTimestampUs), 80u);
}

TEST(PMTrackLayout, Stats) {
    EXPECT_EQ(sizeof(pmt_stats_t), 40u);
    EXPECT_EQ(alignof(pmt_stats_t), 8u);
    EXPECT_EQ(offsetof(pmt_stats_t, seq), 0u);
    EXPECT_EQ(offsetof(pmt_stats_t, deviceTimestampUs), 8u);
    EXPECT_EQ(offsetof(pmt_stats_t, perceptionMs), 16u);
    EXPECT_EQ(offsetof(pmt_stats_t, latencyMs), 20u);
    EXPECT_EQ(offsetof(pmt_stats_t, depthFps), 24u);
    EXPECT_EQ(offsetof(pmt_stats_t, irFps), 28u);
    EXPECT_EQ(offsetof(pmt_stats_t, droppedFrames), 32u);
    EXPECT_EQ(offsetof(pmt_stats_t, deviceState), 36u);
}

TEST(PMTrackLayout, Config) {
    EXPECT_EQ(PMT_MAX_PATH, 260);
    EXPECT_EQ(PMT_MAX_HOST, 64);
    EXPECT_EQ(sizeof(pmt_config_t), 848u);
    EXPECT_EQ(alignof(pmt_config_t), 4u);
    EXPECT_EQ(offsetof(pmt_config_t, rigProfilePath), 0u);
    EXPECT_EQ(offsetof(pmt_config_t, cataloguePath), 260u);
    EXPECT_EQ(offsetof(pmt_config_t, replayPath), 520u);
    EXPECT_EQ(offsetof(pmt_config_t, oscOutHost), 780u);
    EXPECT_EQ(offsetof(pmt_config_t, oscOutPort), 844u);
}

TEST(PMTrackLayout, EnumValues) {
    EXPECT_EQ(PMT_OK, 0);
    EXPECT_EQ(PMT_ERROR_UNKNOWN, 6);
    EXPECT_EQ(PMT_CLASS_MOLD, 2);
    EXPECT_EQ(PMT_STATE_REMOVED, 6);
}

TEST(PMTrackLayout, StatsEx) {
    EXPECT_EQ(sizeof(pmt_stats_ex_t), 64u);
    EXPECT_EQ(alignof(pmt_stats_ex_t), 8u);
    EXPECT_EQ(offsetof(pmt_stats_ex_t, base), 0u);
    EXPECT_EQ(offsetof(pmt_stats_ex_t, perceptionP50Ms), 40u);
    EXPECT_EQ(offsetof(pmt_stats_ex_t, perceptionP95Ms), 44u);
    EXPECT_EQ(offsetof(pmt_stats_ex_t, latencyP50Ms), 48u);
    EXPECT_EQ(offsetof(pmt_stats_ex_t, latencyP95Ms), 52u);
    EXPECT_EQ(offsetof(pmt_stats_ex_t, objectCount), 56u);
    EXPECT_EQ(offsetof(pmt_stats_ex_t, reserved), 60u);
}
