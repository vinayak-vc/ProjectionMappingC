// Logging and rotating file sink (card M2-12 / BT-35).
#include <gtest/gtest.h>

#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#include "PMTrack/C_API/TrackerAPI.h"
#include "PMTrack/Core/Log.h"

namespace fs = std::filesystem;

namespace {

fs::path TempDir(const char* name) {
    fs::path p = fs::temp_directory_path() / name;
    fs::remove_all(p);
    fs::create_directories(p);
    return p;
}

std::string ReadAll(const fs::path& p) {
    std::ifstream in(p);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

// Local noon of the given day offset from a fixed base date (avoids DST edge cases).
std::time_t DayAt(int dayOffset) {
    std::tm tmv{};
    tmv.tm_year = 2026 - 1900;
    tmv.tm_mon = 11;
    tmv.tm_mday = 1 + dayOffset;
    tmv.tm_hour = 12;
    tmv.tm_isdst = -1;
    return std::mktime(&tmv);
}

struct Captured {
    std::vector<std::pair<int, std::string>> lines;
};

void Capture(pmsdk::LogLevel level, std::string_view msg, void* user) {
    static_cast<Captured*>(user)->lines.emplace_back(static_cast<int>(level), std::string(msg));
}

} // namespace

TEST(PMTrackLogSink, WritesDatedFileAndAppends) {
    const fs::path dir = TempDir("pmtrack_log_basic");
    {
        pmt::RotatingFileSink sink(dir.string(), 7);
        sink.Write("first", DayAt(0));
        sink.Write("second", DayAt(0));
    }
    const fs::path f =
        dir / pmt::RotatingFileSink::FileNameFor(pmt::RotatingFileSink::DateStamp(DayAt(0)));
    ASSERT_TRUE(fs::exists(f));
    EXPECT_EQ(ReadAll(f), "first\nsecond\n");
    fs::remove_all(dir);
}

TEST(PMTrackLogSink, RotatesDailyAndKeepsSevenDays) {
    const fs::path dir = TempDir("pmtrack_log_rotate");
    {
        pmt::RotatingFileSink sink(dir.string(), 7);
        for (int d = 0; d <= 12; ++d)
            sink.Write("day " + std::to_string(d), DayAt(d));
        // Writing at day 12 keeps days 5..12 (today and the 7 days before it) = 8 files; older
        // purged.
        EXPECT_EQ(sink.CountFiles(), 8);
    }
    for (int d = 0; d <= 12; ++d) {
        const fs::path f =
            dir / pmt::RotatingFileSink::FileNameFor(pmt::RotatingFileSink::DateStamp(DayAt(d)));
        EXPECT_EQ(fs::exists(f), d >= 5) << "day " << d;
    }
    fs::remove_all(dir);
}

TEST(PMTrackLogSink, PurgesPreExistingOldFilesAndLeavesOthers) {
    const fs::path dir = TempDir("pmtrack_log_purge");
    std::ofstream(dir / "pmtrack-20200101.log") << "old\n";
    std::ofstream(dir / "notes.txt") << "keep\n";
    std::ofstream(dir / "pmtrack-latest.log") << "keep\n";
    {
        pmt::RotatingFileSink sink(dir.string(), 7);
        sink.Write("now", DayAt(0));
    }
    EXPECT_FALSE(fs::exists(dir / "pmtrack-20200101.log"));
    EXPECT_TRUE(fs::exists(dir / "notes.txt"));
    EXPECT_TRUE(fs::exists(dir / "pmtrack-latest.log"));
    fs::remove_all(dir);
}

TEST(PMTrackLog, LevelFilteringCallbackAndFile) {
    const fs::path dir = TempDir("pmtrack_log_global");
    Captured cap;
    pmt::log::SetCallback(&Capture, &cap);
    pmt::log::SetLevel(pmsdk::LogLevel::Info);
    ASSERT_TRUE(pmt::log::ConfigureFile(dir.string(), 7).ok);
    pmt::log::Debug("hidden");
    pmt::log::Info("visible info");
    pmt::log::Warn("visible warn");
    pmt::log::SetLevel(pmsdk::LogLevel::Debug);
    EXPECT_TRUE(pmt::log::Enabled(pmsdk::LogLevel::Debug));
    pmt::log::Debug("now visible");
    pmt::log::DisableFile();
    pmt::log::SetCallback(nullptr, nullptr);
    pmt::log::SetLevel(pmsdk::LogLevel::Info);

    ASSERT_EQ(cap.lines.size(), 3u);
    EXPECT_EQ(cap.lines[0].second, "visible info");
    EXPECT_EQ(cap.lines[2].first, static_cast<int>(pmsdk::LogLevel::Debug));

    std::string all;
    for (const auto& e : fs::directory_iterator(dir))
        all += ReadAll(e.path());
    EXPECT_EQ(all.find("hidden"), std::string::npos);
    EXPECT_NE(all.find("[INFO ] visible info"), std::string::npos);
    EXPECT_NE(all.find("[WARN ] visible warn"), std::string::npos);
    EXPECT_NE(all.find("[DEBUG] now visible"), std::string::npos);
    fs::remove_all(dir);
}

TEST(PMTrackLog, CApiConfigureValidatesAndCallbackReceivesDeviceEvents) {
    EXPECT_EQ(pmt_log_configure(nullptr, 0, 7), PMT_ERROR_INVALID_ARGUMENT);
    EXPECT_EQ(pmt_log_configure(nullptr, 9, 7), PMT_ERROR_INVALID_ARGUMENT);

    static std::vector<std::string> seen;
    seen.clear();
    pmt_log_set_callback([](int32_t level, const char* msg,
                            void*) { seen.push_back(std::to_string(level) + ":" + msg); },
                         nullptr);
    ASSERT_EQ(pmt_log_configure(nullptr, 2, 7), PMT_OK);

    pmt_config_t cfg;
    pmt_config_default(&cfg);
    std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "synthetic:fps=100,w=16,h=16");
    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    ASSERT_NE(t, nullptr);
    ASSERT_EQ(pmt_tracker_start(t), PMT_OK);
    pmt_tracker_stop(t);
    pmt_tracker_destroy(t);
    pmt_log_set_callback(nullptr, nullptr);

    bool started = false, stopped = false;
    for (const auto& l : seen) {
        if (l.rfind("2:tracker started", 0) == 0)
            started = true; // info level
        if (l.rfind("2:tracker stopped", 0) == 0)
            stopped = true;
    }
    EXPECT_TRUE(started);
    EXPECT_TRUE(stopped);
}
