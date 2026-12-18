/**
 * @file ServiceConfig.cpp
 * @brief CLI parsing and network security policy of PMTrackService.
 */
#include "ServiceConfig.h"

#include <algorithm>
#include <cstdlib>
#include <sstream>

namespace pmt::service {

std::string UsageText() {
    return
        "PMTrackService - tabletop tracker, OSC v1 over UDP (docs/06_Interfaces_v1.md section 3)\n"
        "\n"
        "usage: PMTrackService --rig <rig.json> --catalog <dir> [source] [options]\n"
        "\n"
        "source (default: live OAK device via the PMTrackOak plugin; no plugin or camera -> exit 6):\n"
        "  --replay <session dir>     replay a recorded session in real time\n"
        "  --synthetic                deterministic synthetic source (testing)\n"
        "  --loop                     restart a replay when it ends\n"
        "  --fast                     replay as fast as possible instead of in real time\n"
        "options:\n"
        "  --rig <file>               rig profile (pmartgen.rig/1)\n"
        "  --catalog <dir>            object catalogue (content/objects)\n"
        "  --osc-out <ip:port>        tracking output target (default 127.0.0.1:9100)\n"
        "  --osc-in <ip:port>         command input bind address (default 127.0.0.1:9101)\n"
        "  --record <dir>             record the session into <dir>/session_<time> from launch on\n"
        "                             (and allow the record_start command)\n"
        "  --log-dir <dir>            rotating log files (pmtrack-YYYYMMDD.log); default console only\n"
        "  --verbose                  debug logging (every track state transition)\n"
        "  --exit-when-done           exit 0 when a replay (without --loop) has ended\n"
        "  --max-seconds <n>          exit 0 after n seconds (demo/test aid)\n"
        "  --bg-frames <n>            learn the EMPTY table's depth over n frames at start and subtract it\n"
        "                             (cancels a static surface bias under projection; keep the table clear)\n"
        "  --depth-threshold <mm>     height above the table that counts as an object (default 8)\n"
        "  --silhouette               detect object.generic as dark shapes against the projection in the IR\n"
        "                             image (for surfaces where depth fails under projector light)\n"
        "  --silhouette-dark <pct>    dark threshold, % of the local brightness (default 40)\n"
        "security (both sockets are loopback-only unless allowed):\n"
        "  --allow-remote             permit a non-loopback --osc-out target / --osc-in bind address ...\n"
        "  --allow-ip <ip>[,<ip>]     ... which then must be in this allowlist (repeatable). Datagrams from\n"
        "                             other sources are dropped.\n"
        "  --help, --version\n"
        "\n"
        "exit codes: 0 ok, 2 usage, 3 security policy, 4 rig profile, 5 catalogue, 6 source/device,\n"
        "            7 socket (bind/port in use), 8 internal error\n"
        "OSC input accepted: /pm/v1/cmd s  (health, reload_rig, reload_catalog, record_start, record_stop,\n"
        "                                   release_device, acquire_device)\n";
}

namespace {

bool ParseInt(const std::string& s, long lo, long hi, long* out) {
    if (s.empty() || s.size() > 9 || s.find_first_not_of("0123456789") != std::string::npos)
        return false;
    const long v = std::strtol(s.c_str(), nullptr, 10);
    if (v < lo || v > hi)
        return false;
    *out = v;
    return true;
}

} // namespace

ParseOutcome ParseArgs(int argc, const char* const* argv, ServiceOptions* o, std::string* error) {
    auto fail = [&](const std::string& m) {
        *error = m;
        return ParseOutcome::Error;
    };
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto value = [&](std::string* v) {
            if (i + 1 >= argc)
                return false;
            *v = argv[++i];
            return true;
        };
        std::string v;
        if (a == "--help" || a == "-h")
            return ParseOutcome::Help;
        if (a == "--version")
            return ParseOutcome::Version;
        if (a == "--synthetic") o->synthetic = true;
        else if (a == "--loop") o->loop = true;
        else if (a == "--fast") o->fast = true;
        else if (a == "--verbose") o->debugLog = true;
        else if (a == "--allow-remote") o->allowRemote = true;
        else if (a == "--exit-when-done") o->exitWhenDone = true;
        else if (a == "--silhouette") o->silhouette = true;
        else if (a == "--rig" || a == "--catalog" || a == "--replay" || a == "--record" || a == "--log-dir" ||
                 a == "--osc-out" || a == "--osc-in" || a == "--allow-ip" || a == "--max-seconds" ||
                 a == "--hello-interval-ms" || a == "--stats-interval-ms" || a == "--bg-frames" ||
                 a == "--depth-threshold" || a == "--silhouette-dark") {
            if (!value(&v))
                return fail(a + " needs a value");
            if (v.empty())
                return fail(a + " value is empty");
            if (a == "--rig") o->rigPath = v;
            else if (a == "--catalog") o->catalogPath = v;
            else if (a == "--replay") o->replayPath = v;
            else if (a == "--record") o->recordDir = v;
            else if (a == "--log-dir") o->logDir = v;
            else if (a == "--osc-out" || a == "--osc-in") {
                net::Endpoint ep;
                Result r = net::Endpoint::Parse(v, &ep);
                if (!r)
                    return fail(a + ": " + r.message);
                if (a == "--osc-out") {
                    if (ep.port == 0)
                        return fail("--osc-out: port must be 1..65535");
                    o->oscOut = ep;
                } else {
                    o->oscIn = ep;
                }
            } else if (a == "--allow-ip") {
                std::stringstream ss(v);
                std::string ip;
                while (std::getline(ss, ip, ',')) {
                    if (!net::IsValidIpv4(ip))
                        return fail("--allow-ip: not an IPv4 address: '" + ip + "'");
                    o->allowIps.push_back(ip);
                }
            } else if (a == "--bg-frames") {
                long n;
                if (!ParseInt(v, 0, 10000, &n))
                    return fail("--bg-frames: expected 0..10000");
                o->bgFrames = static_cast<int>(n);
            } else if (a == "--silhouette-dark") {
                long n;
                if (!ParseInt(v, 5, 95, &n))
                    return fail("--silhouette-dark: expected 5..95 (% of the local brightness)");
                o->silhouetteDarkPct = static_cast<int>(n);
            } else if (a == "--depth-threshold") {
                long n;
                if (!ParseInt(v, 3, 100, &n))
                    return fail("--depth-threshold: expected 3..100 (mm)");
                o->depthThresholdMm = static_cast<double>(n);
            } else if (a == "--max-seconds") {
                long n;
                if (!ParseInt(v, 1, 86400 * 30, &n))
                    return fail("--max-seconds: expected 1..2592000");
                o->maxSeconds = static_cast<double>(n);
            } else {
                long n;
                if (!ParseInt(v, 10, 600000, &n))
                    return fail(a + ": expected 10..600000");
                (a == "--hello-interval-ms" ? o->helloIntervalMs : o->statsIntervalMs) = static_cast<int>(n);
            }
        } else {
            return fail("unknown argument '" + a + "' (see --help)");
        }
    }
    if (o->synthetic && !o->replayPath.empty())
        return fail("--synthetic and --replay are mutually exclusive");
    if (o->loop && o->replayPath.empty())
        return fail("--loop needs --replay");
    if (o->fast && o->replayPath.empty())
        return fail("--fast needs --replay");
    if (o->exitWhenDone && o->loop)
        return fail("--exit-when-done cannot be combined with --loop");
    return ParseOutcome::Run;
}

Result CheckSecurity(const ServiceOptions& o) {
    const bool outRemote = !net::IsLoopback(o.oscOut.ip);
    const bool inRemote = !net::IsLoopback(o.oscIn.ip);
    if (!outRemote && !inRemote)
        return Result::Ok(); // allowlist flags are harmless without remote use
    if (!o.allowRemote)
        return Result::Fail(std::string("non-loopback ") + (outRemote ? "--osc-out " + o.oscOut.ip : "--osc-in " + o.oscIn.ip) +
                            " requires --allow-remote and --allow-ip <ip> (sockets are localhost-only by default)");
    if (o.allowIps.empty())
        return Result::Fail("--allow-remote requires --allow-ip <ip> (an allowlist is mandatory for remote use)");
    if (outRemote && std::find(o.allowIps.begin(), o.allowIps.end(), o.oscOut.ip) == o.allowIps.end())
        return Result::Fail("--osc-out " + o.oscOut.ip + " is not in the --allow-ip allowlist");
    return Result::Ok();
}

bool SourceAllowed(const ServiceOptions& o, const std::string& srcIp) {
    if (net::IsLoopback(srcIp))
        return true;
    if (!o.allowRemote)
        return false;
    return std::find(o.allowIps.begin(), o.allowIps.end(), srcIp) != o.allowIps.end();
}

} // namespace pmt::service
