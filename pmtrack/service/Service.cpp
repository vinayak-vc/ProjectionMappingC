/**
 * @file Service.cpp
 * @brief PMTrackService run loop (see Service.h).
 */
#include "Service.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <thread>

#include "PMTrack/Core/Log.h"
#include "PMTrack/Core/Version.h"
#include "PMTrack/Pipeline/TrackerCore.h"
#include "Protocol.h"

namespace pmt::service {

namespace {

using Clock = std::chrono::steady_clock;

int64_t MsSince(Clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
}

std::string VersionString() {
    return std::to_string(PMTRACK_VERSION_MAJOR) + "." + std::to_string(PMTRACK_VERSION_MINOR) + "." +
           std::to_string(PMTRACK_VERSION_PATCH);
}

const char* LevelName(pmsdk::LogLevel l) {
    switch (l) {
    case pmsdk::LogLevel::Debug: return "debug";
    case pmsdk::LogLevel::Info: return "info";
    case pmsdk::LogLevel::Warn: return "warn";
    default: return "error";
    }
}

void ConsoleSink(pmsdk::LogLevel level, std::string_view msg, void*) {
    const std::time_t t = std::time(nullptr);
    char ts[16] = {};
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    std::strftime(ts, sizeof ts, "%H:%M:%S", &tmv);
    std::fprintf(stderr, "%s [%s] %.*s\n", ts, LevelName(level), static_cast<int>(msg.size()), msg.data());
    std::fflush(stderr);
}

// Whitelist of command strings (validation: lower-case words only, <= 32 bytes).
const std::set<std::string>& KnownCommands() {
    static const std::set<std::string> k = {"health",        "reload_rig",     "reload_catalog", "record_start",
                                            "record_stop",   "release_device", "acquire_device"};
    return k;
}

bool CommandSyntaxOk(const std::string& s) {
    if (s.empty() || s.size() > 32)
        return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || c == '_'))
            return false;
    return true;
}

std::string TimestampName() {
    const std::time_t t = std::time(nullptr);
    char buf[32] = {};
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    std::strftime(buf, sizeof buf, "session_%Y%m%d_%H%M%S", &tmv);
    return buf;
}

} // namespace

struct Service::Impl {
    pmt_config_t cfg{};
    std::unique_ptr<TrackerCore> core;
    net::UdpSocket out, in;
    std::string rigId = "none";
    // Command-input guards.
    double tokens = 20.0;
    Clock::time_point lastRefill = Clock::now();
    int logBudget = 5;
    Clock::time_point logWindow = Clock::now();
    bool released = false;
    // Counters (atomics: the perception thread updates the snapshot ones).
    std::atomic<int64_t> datagramsIn{0}, datagramsDropped{0}, commandsOk{0}, commandsFailed{0}, snapshotsSent{0},
        bundlesSent{0};
    std::atomic<int64_t> lastSeq{0}, lastTs{0};
};

Service::Service(ServiceOptions options) : impl_(new Impl), opt_(std::move(options)) {}
Service::~Service() = default;

bool Service::WaitReady(int timeoutMs) const {
    const auto t0 = Clock::now();
    while (!ready_.load() && !finished_.load()) {
        if (MsSince(t0) > timeoutMs)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return ready_.load();
}

ServiceCounters Service::counters() const {
    ServiceCounters c;
    c.datagramsIn = impl_->datagramsIn.load();
    c.datagramsDropped = impl_->datagramsDropped.load();
    c.commandsOk = impl_->commandsOk.load();
    c.commandsFailed = impl_->commandsFailed.load();
    c.snapshotsSent = impl_->snapshotsSent.load();
    c.bundlesSent = impl_->bundlesSent.load();
    return c;
}

int Service::Run() {
    struct Finish {
        std::atomic<bool>& f;
        ~Finish() { f.store(true); }
    } finish{finished_};
    try {
        Impl& s = *impl_;
        const ServiceOptions& o = opt_;

        if (Result r = CheckSecurity(o); !r) {
            std::fprintf(stderr, "PMTrackService: security policy: %s\n", r.message.c_str());
            return kExitSecurity;
        }

        // --- logging ---
        log::SetLevel(o.debugLog ? pmsdk::LogLevel::Debug : pmsdk::LogLevel::Info);
        if (!quiet_)
            log::SetCallback(&ConsoleSink, nullptr);
        if (!o.logDir.empty()) {
            if (Result r = log::ConfigureFile(o.logDir, 7); !r)
                log::Warn("cannot open the log directory, continuing with console only: " + r.message);
        }
        struct LogGuard {
            ~LogGuard() {
                log::SetCallback(nullptr, nullptr);
                log::DisableFile();
            }
        } logGuard;
        log::Info("PMTrackService " + VersionString() + " starting; osc-out " + o.oscOut.ToString() + ", osc-in " +
                  o.oscIn.ToString() + (o.allowRemote ? " (remote allowed, allowlist " + std::to_string(o.allowIps.size()) + " ip)" : " (localhost only)"));

        // --- tracker ---
        const std::string replay = o.synthetic ? "synthetic:"
                                   : o.replayPath.empty() ? ""
                                                          : o.replayPath + ((o.loop || o.fast) ? std::string("?") + (o.fast ? "fast" : "") +
                                                                                                   (o.fast && o.loop ? "," : "") + (o.loop ? "loop" : "")
                                                                                                : "");
        if (o.rigPath.size() >= PMT_MAX_PATH || o.catalogPath.size() >= PMT_MAX_PATH || replay.size() >= PMT_MAX_PATH) {
            log::Error("a path is longer than " + std::to_string(PMT_MAX_PATH - 1) + " characters");
            return kExitUsage;
        }
        std::snprintf(s.cfg.rigProfilePath, sizeof s.cfg.rigProfilePath, "%s", o.rigPath.c_str());
        std::snprintf(s.cfg.cataloguePath, sizeof s.cfg.cataloguePath, "%s", o.catalogPath.c_str());
        std::snprintf(s.cfg.replayPath, sizeof s.cfg.replayPath, "%s", replay.c_str());
        s.core = std::make_unique<TrackerCore>(s.cfg);
        {
            DepthConfig dc;
            dc.backgroundFrames = o.bgFrames;
            if (o.depthThresholdMm > 0.0)
                dc.thresholdMm = o.depthThresholdMm;
            s.core->SetDepthConfig(dc);
            SilhouetteConfig sc;
            if (o.silhouetteDarkPct > 0)
                sc.darkRatio = o.silhouetteDarkPct / 100.0;
            s.core->SetSilhouette(o.silhouette, sc);
            if (o.bgFrames > 0)
                log::Info("depth: learning the empty table over " + std::to_string(o.bgFrames) +
                          " frames at start (keep it clear)");
        }
        pmt_status_t st = PMT_OK;
        if (Result r = s.core->Init(&st); !r) {
            log::Error("startup failed: " + r.message);
            return st == PMT_ERROR_CALIBRATION ? kExitRig : kExitCatalog;
        }
        if (auto rig = s.core->rig())
            s.rigId = rig->profile.rigId;

        // --- sockets ---
        if (Result r = s.out.Open(); !r) {
            log::Error(r.message);
            return kExitSocket;
        }
        if (Result r = s.in.Bind(o.oscIn); !r) {
            log::Error(r.message);
            return kExitSocket;
        }
        inPort_.store(s.in.localPort());

        // --- snapshots out: one bundle per snapshot, sent from the perception thread ---
        // Outlines (SKIN-01): after the snapshot, each changed outline once, and every outline again every 500 ms
        // (UDP may drop a bundle; a client that starts late still gets them). Perception thread only.
        struct SentOutline {
            uint32_t version = 0;
            std::chrono::steady_clock::time_point at;
        };
        auto sentOutlines = std::make_shared<std::map<int, SentOutline>>();
        s.core->SetSnapshotObserver([&s, &o, sentOutlines](int64_t seq, int64_t ts, const pmt_object_t* objs, int32_t n) {
            s.lastSeq.store(seq);
            s.lastTs.store(ts);
            for (const auto& b : proto::BuildSnapshotBundles(seq, ts, objs, n)) {
                s.out.SendTo(o.oscOut, b.data(), b.size());
                s.bundlesSent.fetch_add(1);
            }
            s.snapshotsSent.fetch_add(1);
            const auto now = std::chrono::steady_clock::now();
            std::map<int, SentOutline> keep;
            std::vector<Vec2> pts;
            std::vector<float> xy;
            for (int32_t i = 0; i < n; ++i) {
                const int id = objs[i].trackId;
                uint32_t ver = 0;
                if (!s.core->GetOutline(id, &pts, &ver))
                    continue;
                auto it = sentOutlines->find(id);
                if (it != sentOutlines->end() && it->second.version == ver &&
                    now - it->second.at < std::chrono::milliseconds(500)) {
                    keep.emplace(id, it->second);
                    continue;
                }
                xy.clear();
                for (const Vec2& p : pts) {
                    xy.push_back(static_cast<float>(p.x));
                    xy.push_back(static_cast<float>(p.y));
                }
                for (const auto& b : proto::BuildOutlineBundles(id, static_cast<int32_t>(ver & 0x7fffffffu), xy))
                    s.out.SendTo(o.oscOut, b.data(), b.size());
                keep.emplace(id, SentOutline{ver, now});
            }
            sentOutlines->swap(keep);
        });
        if (Result r = s.core->Start(&st); !r) {
            log::Error("cannot start the frame source: " + r.message);
            return kExitSource;
        }

        auto sendMsg = [&s, &o](const osc::Message& m) {
            std::vector<uint8_t> b;
            if (osc::Encode(m, &b))
                s.out.SendTo(o.oscOut, b.data(), b.size());
        };
        auto sendEmptyFrame = [&s, &o]() {
            const auto bundles = proto::BuildSnapshotBundles(s.core->snapshots().LatestSeq(), 0, nullptr, 0);
            for (const auto& b : bundles)
                s.out.SendTo(o.oscOut, b.data(), b.size());
        };
        auto sendHealth = [&]() {
            const StatsReport r = s.core->Stats();
            sendMsg(proto::MakeHealth(r.calibDriftMm, (r.calibFlags & PMT_STATS_FLAG_CALIB_DRIFT) != 0));
        };

        auto startRecording = [&]() -> bool {
            if (o.recordDir.empty()) {
                log::Warn("record_start rejected: the service was started without --record <dir>");
                return false;
            }
            const std::string dir = (std::filesystem::path(o.recordDir) / TimestampName()).string();
            pmt_status_t rs = PMT_OK;
            if (Result r = s.core->StartRecording(dir, &rs); !r) {
                log::Warn("record_start failed: " + r.message);
                return false;
            }
            return true;
        };
        if (!o.recordDir.empty())
            startRecording();

        const auto limitedLog = [&](pmsdk::LogLevel lvl, const std::string& m) {
            if (MsSince(s.logWindow) >= 1000) {
                s.logWindow = Clock::now();
                s.logBudget = 5;
            }
            if (s.logBudget-- > 0)
                log::Write(lvl, m);
        };
        const auto drop = [&](const std::string& why, const std::string& from) {
            s.datagramsDropped.fetch_add(1);
            limitedLog(pmsdk::LogLevel::Warn, "dropped OSC input from " + from + ": " + why);
        };

        // Command execution. Returns false if the (valid) command failed.
        auto execute = [&](const std::string& cmd) -> bool {
            pmt_status_t cs = PMT_OK;
            if (cmd == "health") {
                TrackerCore::DriftReport rep;
                Result r = s.core->HealthCheck(&rep, &cs);
                if (!r)
                    log::Warn("health: " + r.message);
                sendHealth();
                return static_cast<bool>(r);
            }
            if (cmd == "reload_rig") {
                Result r = s.core->ReloadRig(&cs);
                if (r)
                    if (auto rig = s.core->rig())
                        s.rigId = rig->profile.rigId;
                return static_cast<bool>(r); // failures are logged by the tracker; the old profile stays
            }
            if (cmd == "reload_catalog")
                return static_cast<bool>(s.core->ReloadCatalog(&cs));
            if (cmd == "record_start")
                return startRecording();
            if (cmd == "record_stop") {
                Result r = s.core->StopRecording(&cs);
                if (!r)
                    log::Warn("record_stop: " + r.message);
                return static_cast<bool>(r);
            }
            if (cmd == "release_device") {
                if (s.released) {
                    log::Info("release_device: already released");
                    return true;
                }
                s.core->Stop(); // frees the camera (live); a replay is simply stopped (a pause)
                s.released = true;
                sendEmptyFrame(); // receivers drop their objects
                log::Info("device released (" + std::string(replay.empty() ? "live device" : "source stopped") + ")");
                return true;
            }
            if (cmd == "acquire_device") {
                if (!s.released) {
                    log::Info("acquire_device: not released");
                    return true;
                }
                Result r = s.core->Start(&cs);
                if (!r) {
                    log::Error("acquire_device failed: " + r.message);
                    return false;
                }
                s.released = false;
                log::Info("device acquired");
                return true;
            }
            return false;
        };

        const auto handleDatagram = [&](const uint8_t* data, size_t n, const net::Endpoint& from) {
            if (!SourceAllowed(o, from.ip))
                return drop("source address not allowed", from.ip);
            if (n > osc::kMaxPacket)
                return drop("datagram larger than 1400 bytes", from.ip);
            std::vector<osc::Message> msgs;
            if (Result r = osc::Decode(data, n, osc::DecodeLimits{}, &msgs); !r)
                return drop("malformed OSC (" + r.message + ")", from.ip);
            for (const osc::Message& m : msgs) {
                std::string cmd;
                if (m.address != proto::kCmd)
                    { drop("unknown address '" + m.address + "'", from.ip); continue; }
                if (m.Tags() != "s")
                    { drop("/pm/v1/cmd expects type tags ',s', got ',"+ m.Tags() + "'", from.ip); continue; }
                cmd = m.args[0].s;
                if (!CommandSyntaxOk(cmd))
                    { drop("invalid command string", from.ip); continue; }
                if (KnownCommands().count(cmd) == 0)
                    { drop("unknown command '" + cmd + "'", from.ip); continue; }
                // Token bucket: 20 commands per second, burst 20.
                const double dt = static_cast<double>(MsSince(s.lastRefill)) / 1000.0;
                s.lastRefill = Clock::now();
                s.tokens = std::min(20.0, s.tokens + dt * 20.0);
                if (s.tokens < 1.0)
                    { drop("command rate limit exceeded", from.ip); continue; }
                s.tokens -= 1.0;
                log::Info("command '" + cmd + "' from " + from.ip);
                if (execute(cmd))
                    s.commandsOk.fetch_add(1);
                else
                    s.commandsFailed.fetch_add(1);
            }
        };

        // --- ready: hello right away, then the periodic loop ---
        sendMsg(proto::MakeHello(VersionString(), s.rigId));
        log::Info("running (rig " + s.rigId + "), command port " + std::to_string(s.in.localPort()));
        ready_.store(true);

        const auto t0 = Clock::now();
        auto nextHello = t0 + std::chrono::milliseconds(o.helloIntervalMs);
        auto nextStats = t0 + std::chrono::milliseconds(o.statsIntervalMs);
        bool startupHealthDone = false;
        int socketErrors = 0;
        uint8_t buf[2048];
        int exitCode = kExitOk;
        for (;;) {
            if (stop_.load())
                break;
            if (o.maxSeconds > 0 && static_cast<double>(MsSince(t0)) / 1000.0 >= o.maxSeconds) {
                log::Info("--max-seconds reached");
                break;
            }
            if (o.exitWhenDone && !s.released && s.core->Stats().deviceState == 2) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200)); // let the last bundles leave
                log::Info("replay finished");
                break;
            }
            net::Endpoint from;
            const int n = s.in.RecvFrom(buf, sizeof buf, 20, &from);
            if (n < 0) {
                if (++socketErrors > 100) {
                    log::Error("command socket keeps failing, giving up");
                    exitCode = kExitSocket;
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            } else if (n > 0) {
                socketErrors = 0;
                s.datagramsIn.fetch_add(1);
                handleDatagram(buf, static_cast<size_t>(n), from);
            }
            const auto now = Clock::now();
            if (now >= nextHello) {
                nextHello += std::chrono::milliseconds(o.helloIntervalMs);
                sendMsg(proto::MakeHello(VersionString(), s.rigId));
            }
            if (now >= nextStats) {
                nextStats += std::chrono::milliseconds(o.statsIntervalMs);
                const StatsReport sr = s.core->Stats();
                sendMsg(proto::MakeStats(sr));
                sendMsg(proto::MakeStatus(sr.calibFlags));
                sendHealth();
            }
            // Health check at start (C6): once as soon as a corner marker was seen, or give up after 10 s.
            if (!startupHealthDone && !s.released) {
                TrackerCore::DriftReport rep;
                pmt_status_t hs = PMT_OK;
                Result r = s.core->HealthCheck(&rep, &hs);
                if (r) {
                    startupHealthDone = true;
                } else if (hs == PMT_ERROR_CALIBRATION) {
                    log::Info("startup health check unavailable: " + r.message);
                    startupHealthDone = true;
                } else if (MsSince(t0) > 10000) {
                    log::Warn("startup health check: no corner marker seen within 10 s");
                    startupHealthDone = true;
                }
            }
        }
        log::Info("shutting down");
        s.core->Stop();
        s.in.Close();
        s.out.Close();
        return exitCode;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "PMTrackService: internal error: %s\n", e.what());
        return kExitInternal;
    } catch (...) {
        std::fprintf(stderr, "PMTrackService: internal error\n");
        return kExitInternal;
    }
}

} // namespace pmt::service
