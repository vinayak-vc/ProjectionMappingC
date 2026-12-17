/**
 * @file Log.h
 * @brief PMTrack logging (D-061). Reuses the SDK's `PMSDK/Core/Log.h` vocabulary (pmsdk::LogLevel
 *        and pmsdk::LogCallback) but not its exported Logger class, because PMTrackSDK does not
 * link pmsdk (D-060). Adds a rotating daily file sink: `<dir>/pmtrack-YYYYMMDD.log`, 7 days kept.
 *
 * Like the SDK, nothing is written to files or stdout unless the host opts in (callback and/or
 * pmt::log::ConfigureFile / pmt_log_configure). Thread-safe; never throws.
 */
#pragma once

#include <ctime>
#include <memory>
#include <string>
#include <string_view>

#include "PMSDK/Core/Log.h"
#include "PMTrack/Core/Result.h"

namespace pmt {

/**
 * @brief Daily rotating file sink. Class is exposed for tests (injectable time); production code
 *        goes through pmt::log. Thread-safety: internally synchronised.
 */
class RotatingFileSink {
public:
    /**
     * @param dir Directory (created if missing).
     * @param keepDays Files whose date stamp is older than today - keepDays days are deleted.
     */
    RotatingFileSink(std::string dir, int keepDays);
    ~RotatingFileSink();
    RotatingFileSink(const RotatingFileSink&) = delete;
    RotatingFileSink& operator=(const RotatingFileSink&) = delete;

    /** @brief Append one line (rotates and purges when the local date changes at @p now). */
    void Write(std::string_view line, std::time_t now);

    /** @brief "YYYYMMDD" of the local date of @p t. */
    static std::string DateStamp(std::time_t t);
    /** @brief File name for a date stamp: "pmtrack-YYYYMMDD.log". */
    static std::string FileNameFor(const std::string& stamp);
    /** @brief Number of log files currently in the directory. */
    int CountFiles() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

namespace log {

/** @brief Minimum level delivered (default Info). */
void SetLevel(pmsdk::LogLevel level) noexcept;
pmsdk::LogLevel GetLevel() noexcept;
/** @brief True if a message at @p level would be delivered (check before formatting). */
bool Enabled(pmsdk::LogLevel level) noexcept;
/** @brief Host callback (null clears). Invoked on the logging thread. */
void SetCallback(pmsdk::LogCallback cb, void* userData) noexcept;
/**
 * @brief Enable the rotating file sink. @p dir empty = "logs". @p keepDays >= 1 (default 7).
 */
Result ConfigureFile(const std::string& dir, int keepDays = 7);
/** @brief Disable the file sink (closes the file). */
void DisableFile() noexcept;

/** @brief Deliver a message to the callback and file sink. Never throws. */
void Write(pmsdk::LogLevel level, std::string_view message) noexcept;
inline void Debug(std::string_view m) noexcept {
    Write(pmsdk::LogLevel::Debug, m);
}
inline void Info(std::string_view m) noexcept {
    Write(pmsdk::LogLevel::Info, m);
}
inline void Warn(std::string_view m) noexcept {
    Write(pmsdk::LogLevel::Warn, m);
}
inline void Error(std::string_view m) noexcept {
    Write(pmsdk::LogLevel::Error, m);
}

} // namespace log
} // namespace pmt
