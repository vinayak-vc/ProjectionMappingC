/**
 * @file Service.h
 * @brief The PMTrackService run loop: tracker + OSC v1 output + validated command input.
 *
 * Threads: the caller of Run() (command input, timers: hello every 5 s, stats + health at 1 Hz = heartbeat),
 * plus the tracker's capture and perception threads; the perception thread sends one OSC bundle per
 * snapshot (UDP sends are thread-safe). RequestStop() may be called from any thread or a signal handler.
 */
#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <string>

#include "Net.h"
#include "ServiceConfig.h"

namespace pmt {
class TrackerCore;
}

namespace pmt::service {

/** @brief Monotonic counters for diagnostics and tests. */
struct ServiceCounters {
    int64_t datagramsIn = 0;       ///< Datagrams received on the command socket.
    int64_t datagramsDropped = 0;  ///< ... dropped (source, size, malformed, wrong address/type, rate limit, unknown command).
    int64_t commandsOk = 0;
    int64_t commandsFailed = 0;    ///< Valid commands whose execution failed (e.g. reload_rig with a bad file).
    int64_t snapshotsSent = 0;
    int64_t bundlesSent = 0;
};

class Service {
public:
    explicit Service(ServiceOptions options);
    ~Service();
    Service(const Service&) = delete;
    Service& operator=(const Service&) = delete;

    /** @brief Run until stop is requested (or --exit-when-done / --max-seconds). Returns an ExitCode. */
    int Run();
    /** @brief Ask Run() to return (async-signal-safe: one atomic store). */
    void RequestStop() noexcept { stop_.store(true); }
    /** @brief Wait until Run() has bound its sockets and started the tracker, or has failed/returned. */
    bool WaitReady(int timeoutMs) const;
    /** @brief The bound command port (valid once ready; useful with --osc-in <ip>:0). */
    uint16_t oscInPort() const { return inPort_.load(); }
    ServiceCounters counters() const;
    /** @brief Mute the console log sink (tests). */
    void SetQuiet(bool q) { quiet_ = q; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::atomic<bool> stop_{false};
    std::atomic<bool> ready_{false};
    std::atomic<bool> finished_{false};
    std::atomic<uint16_t> inPort_{0};
    bool quiet_ = false;
    ServiceOptions opt_;
};

} // namespace pmt::service
