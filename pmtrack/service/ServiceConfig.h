/**
 * @file ServiceConfig.h
 * @brief Command line options, security policy and exit codes of PMTrackService.
 */
#pragma once

#include <string>
#include <vector>

#include "Net.h"
#include "PMTrack/Core/Result.h"

namespace pmt::service {

/** @brief Process exit codes (stable; for a watchdog or a Windows service wrapper). */
enum ExitCode : int {
    kExitOk = 0,          ///< Clean shutdown (Ctrl+C / SIGTERM / --exit-when-done / --max-seconds) or --help/--version.
    kExitUsage = 2,       ///< Bad or missing command line arguments.
    kExitSecurity = 3,    ///< Non-loopback target/bind without --allow-remote and --allow-ip.
    kExitRig = 4,         ///< The rig profile (--rig) could not be loaded.
    kExitCatalog = 5,     ///< The catalogue (--catalog) could not be loaded.
    kExitSource = 6,      ///< The frame source could not be started (live device missing, session unreadable).
    kExitSocket = 7,      ///< A UDP socket could not be created or bound (port in use).
    kExitInternal = 8     ///< Unexpected internal error (exception).
};

/** @brief Everything the service is configured with. */
struct ServiceOptions {
    std::string rigPath, catalogPath;
    std::string replayPath;      ///< Session folder (--replay); empty with !synthetic = live device.
    bool synthetic = false;      ///< --synthetic: the deterministic synthetic source.
    bool loop = false;           ///< --loop: restart a replay at its end.
    bool fast = false;           ///< --fast: replay as fast as possible (tests/batch).
    net::Endpoint oscOut{"127.0.0.1", 9100};
    net::Endpoint oscIn{"127.0.0.1", 9101};
    std::string recordDir;       ///< --record: base folder; recording starts at launch (session_<time> sub-folder).
    std::string logDir;          ///< --log-dir: rotating file log; empty = console only.
    bool debugLog = false;       ///< --verbose.
    bool allowRemote = false;    ///< --allow-remote
    std::vector<std::string> allowIps; ///< --allow-ip (repeatable, comma separated).
    bool exitWhenDone = false;   ///< --exit-when-done: exit 0 when a non-looping replay has ended.
    double maxSeconds = 0.0;     ///< --max-seconds (test/demo aid): exit 0 after this long; 0 = no limit.
    int helloIntervalMs = 5000;  ///< --hello-interval-ms (test aid).
    int statsIntervalMs = 1000;  ///< --stats-interval-ms (test aid).
    bool silhouette = false;     ///< --silhouette: detect generic objects as dark shapes in the IR image.
    int silhouetteDarkPct = 0;   ///< --silhouette-dark: dark threshold in % of the local brightness (0 = default 40).
    int bgFrames = 0;            ///< --bg-frames: learn an empty-table depth reference over n frames at start (0 = off).
    double depthThresholdMm = 0; ///< --depth-threshold: object height threshold in mm (0 = default 8).
};

/** @brief Outcome of ParseArgs. */
enum class ParseOutcome { Run, Help, Version, Error };

/**
 * @brief Parse argv (argv[0] is skipped). On Error, @p error says why (exit code kExitUsage).
 *        Only syntax and values are checked here; see CheckSecurity for the network policy.
 */
ParseOutcome ParseArgs(int argc, const char* const* argv, ServiceOptions* out, std::string* error);

/**
 * @brief Network security policy (plan section 10): both sockets are loopback-only by default.
 *        A non-loopback OSC target or bind address needs --allow-remote and a non-empty --allow-ip list
 *        that contains the OSC target (when remote) and valid IPv4 literals only.
 * @return failure (exit code kExitSecurity) naming the offending flag.
 */
Result CheckSecurity(const ServiceOptions& o);

/** @brief Is datagrams from @p srcIp acceptable on the OSC input socket (loopback always; others only in the allowlist when allowRemote)? */
bool SourceAllowed(const ServiceOptions& o, const std::string& srcIp);

/** @brief Usage text. */
std::string UsageText();

} // namespace pmt::service
