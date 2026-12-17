/**
 * @file Log.cpp
 * @brief PMTrack logging facade and rotating daily file sink.
 */
#include "PMTrack/Core/Log.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace fs = std::filesystem;

namespace pmt {

namespace {

struct LocalTm {
    int y, m, d;
};

LocalTm ToLocal(std::time_t t, std::tm* full = nullptr) {
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    if (full != nullptr)
        *full = tmv;
    return {tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday};
}

/// Days since 1970-01-01 for a civil date (Howard Hinnant's algorithm; timezone independent).
long long DaysFromCivil(long long y, unsigned m, unsigned d) {
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned mp = m > 2 ? m - 3 : m + 9;
    const unsigned doy = (153 * mp + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<long long>(doe) - 719468;
}

/// Parses "pmtrack-YYYYMMDD.log" to a day number; false if the name does not match.
bool DayOfFileName(const std::string& name, long long* day) {
    if (name.size() != 20 || name.compare(0, 8, "pmtrack-") != 0 ||
        name.compare(16, 4, ".log") != 0)
        return false;
    for (size_t i = 8; i < 16; ++i) {
        if (name[i] < '0' || name[i] > '9')
            return false;
    }
    const int y = std::stoi(name.substr(8, 4)), m = std::stoi(name.substr(12, 2)),
              d = std::stoi(name.substr(14, 2));
    if (m < 1 || m > 12 || d < 1 || d > 31)
        return false;
    *day = DaysFromCivil(y, static_cast<unsigned>(m), static_cast<unsigned>(d));
    return true;
}

} // namespace

struct RotatingFileSink::Impl {
    std::mutex mutex;
    std::string dir;
    int keepDays = 7;
    std::string currentStamp;
    std::ofstream file;
};

RotatingFileSink::RotatingFileSink(std::string dir, int keepDays)
    : impl_(std::make_unique<Impl>()) {
    impl_->dir = std::move(dir);
    impl_->keepDays = keepDays < 1 ? 1 : keepDays;
    std::error_code ec;
    fs::create_directories(impl_->dir, ec);
}

RotatingFileSink::~RotatingFileSink() = default;

std::string RotatingFileSink::DateStamp(std::time_t t) {
    const LocalTm l = ToLocal(t);
    char buf[16];
    std::snprintf(buf, sizeof buf, "%04d%02d%02d", l.y, l.m, l.d);
    return buf;
}

std::string RotatingFileSink::FileNameFor(const std::string& stamp) {
    return "pmtrack-" + stamp + ".log";
}

int RotatingFileSink::CountFiles() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    int n = 0;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(impl_->dir, ec)) {
        long long day;
        if (DayOfFileName(e.path().filename().string(), &day))
            ++n;
    }
    return n;
}

void RotatingFileSink::Write(std::string_view line, std::time_t now) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    try {
        const std::string stamp = DateStamp(now);
        if (stamp != impl_->currentStamp || !impl_->file.is_open()) {
            impl_->file.close();
            impl_->currentStamp = stamp;
            impl_->file.open(fs::path(impl_->dir) / FileNameFor(stamp), std::ios::app);
            // Purge files older than keepDays (by the date in the name, not mtime).
            const LocalTm l = ToLocal(now);
            const long long today =
                DaysFromCivil(l.y, static_cast<unsigned>(l.m), static_cast<unsigned>(l.d));
            std::error_code ec;
            for (const auto& e : fs::directory_iterator(impl_->dir, ec)) {
                long long day;
                if (DayOfFileName(e.path().filename().string(), &day) &&
                    day < today - impl_->keepDays) {
                    std::error_code rm;
                    fs::remove(e.path(), rm);
                }
            }
        }
        if (impl_->file.is_open()) {
            impl_->file << line << '\n';
            impl_->file.flush();
        }
    } catch (...) {
        // Logging must never throw.
    }
}

namespace log {
namespace {

std::atomic<int> g_level{static_cast<int>(pmsdk::LogLevel::Info)};
std::mutex g_mutex;
pmsdk::LogCallback g_callback = nullptr;
void* g_userData = nullptr;
std::unique_ptr<RotatingFileSink> g_sink;

const char* Tag(pmsdk::LogLevel l) {
    switch (l) {
    case pmsdk::LogLevel::Trace:
        return "TRACE";
    case pmsdk::LogLevel::Debug:
        return "DEBUG";
    case pmsdk::LogLevel::Info:
        return "INFO ";
    case pmsdk::LogLevel::Warn:
        return "WARN ";
    case pmsdk::LogLevel::Error:
        return "ERROR";
    case pmsdk::LogLevel::Critical:
        return "CRIT ";
    default:
        return "?????";
    }
}

} // namespace

void SetLevel(pmsdk::LogLevel level) noexcept {
    g_level.store(static_cast<int>(level));
}
pmsdk::LogLevel GetLevel() noexcept {
    return static_cast<pmsdk::LogLevel>(g_level.load());
}
bool Enabled(pmsdk::LogLevel level) noexcept {
    return static_cast<int>(level) >= g_level.load() && level != pmsdk::LogLevel::Off;
}

void SetCallback(pmsdk::LogCallback cb, void* userData) noexcept {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_callback = cb;
    g_userData = userData;
}

Result ConfigureFile(const std::string& dir, int keepDays) {
    try {
        const std::string d = dir.empty() ? "logs" : dir;
        std::error_code ec;
        fs::create_directories(d, ec);
        if (ec || !fs::is_directory(d))
            return Result::Fail("log directory '" + d + "' cannot be created");
        auto sink = std::make_unique<RotatingFileSink>(d, keepDays);
        std::lock_guard<std::mutex> lock(g_mutex);
        g_sink = std::move(sink);
        return Result::Ok();
    } catch (const std::exception& e) {
        return Result::Fail(e.what());
    }
}

void DisableFile() noexcept {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_sink.reset();
}

void Write(pmsdk::LogLevel level, std::string_view message) noexcept {
    if (!Enabled(level))
        return;
    try {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_callback != nullptr) {
            try {
                g_callback(level, message, g_userData);
            } catch (...) {
            }
        }
        if (g_sink) {
            const auto nowSys = std::chrono::system_clock::now();
            const std::time_t now = std::chrono::system_clock::to_time_t(nowSys);
            const auto ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(nowSys.time_since_epoch())
                    .count() %
                1000;
            std::tm tmv{};
            ToLocal(now, &tmv);
            char head[48];
            std::snprintf(head, sizeof head, "%04d-%02d-%02d %02d:%02d:%02d.%03d [%s] ",
                          tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min,
                          tmv.tm_sec, static_cast<int>(ms), Tag(level));
            std::string line = head;
            line.append(message);
            g_sink->Write(line, now);
        }
    } catch (...) {
    }
}

} // namespace log
} // namespace pmt
