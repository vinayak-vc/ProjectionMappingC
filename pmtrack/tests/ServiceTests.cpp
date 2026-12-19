// PMTrackService (M2-11): CLI + security policy, exit codes, end-to-end OSC over UDP (in process and as a
// real child process), command handling, validation of hostile input.
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <random>
#include <set>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <signal.h> // kill, SIGKILL (not guaranteed via sys/wait.h on macOS)
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "PMTrack/C_API/TrackerAPI.h"
#include "PMTrack/Pipeline/TrackerCore.h"
#include "Protocol.h"
#include "Service.h"
#include "synthetic/Scenario.h"

using namespace pmt::service;
using pmt_test::Scenario;
using pmt_test::World;
namespace fs = std::filesystem;

namespace {

using Clock = std::chrono::steady_clock;

// ---- session fixtures (rendered once per test binary run) ----
struct TempDir {
    fs::path path;
    explicit TempDir(const char* tag) {
        path = fs::temp_directory_path() / (std::string("pmtrack_svc_") + tag + "_" +
                                            std::to_string(Clock::now().time_since_epoch().count()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

// card (glyph 30) + book that stay put, 60 frames (2 s at 30 fps).
void BuildStatic(Scenario& s) {
    s.AddCard(30, -300, 100, 20);
    s.AddBook(250, -150, 15);
}

// One fixture session per test process. It must be a function-local static OBJECT, not a leaked pointer, so its
// destructor deletes the folder at process exit: ctest runs every test in its own process, and the leaked version
// left a ~55 MB folder in %TEMP% per test run (25 GB after a --repeat loop, which filled the disk).
const std::string& StaticSession() {
    static TempDir dir("static");
    static const std::string path = [] {
        Scenario s(World::Get());
        BuildStatic(s);
        std::string p = (dir.path / "s").string();
        s.WriteSession(p, 60, 1);
        return p;
    }();
    return path;
}

// ---- OSC receiver ----
struct Received {
    pmt::osc::Message msg;
    size_t datagramSize = 0;
    Clock::time_point at;
};

class Receiver {
public:
    Receiver() {
        EXPECT_TRUE(sock_.Bind({"127.0.0.1", 0}));
        th_ = std::thread([this] {
            uint8_t buf[2048];
            while (!stop_.load()) {
                const int n = sock_.RecvFrom(buf, sizeof buf, 20, nullptr);
                if (n <= 0) continue;
                std::vector<pmt::osc::Message> msgs;
                pmt::osc::DecodeLimits lim;
                lim.maxMessages = 256;
                lim.maxPacket = 2048;
                if (!pmt::osc::Decode(buf, static_cast<size_t>(n), lim, &msgs)) {
                    malformed_.fetch_add(1);
                    continue;
                }
                std::lock_guard<std::mutex> l(m_);
                datagrams_.push_back(static_cast<size_t>(n));
                for (auto& m : msgs) all_.push_back({std::move(m), static_cast<size_t>(n), Clock::now()});
            }
        });
    }
    ~Receiver() {
        stop_.store(true);
        th_.join();
    }
    uint16_t port() const { return sock_.localPort(); }
    int malformed() const { return malformed_.load(); }
    std::vector<Received> Snapshot() const {
        std::lock_guard<std::mutex> l(m_);
        return all_;
    }
    size_t MaxDatagram() const {
        std::lock_guard<std::mutex> l(m_);
        size_t m = 0;
        for (size_t d : datagrams_) m = std::max(m, d);
        return m;
    }
    void Clear() {
        std::lock_guard<std::mutex> l(m_);
        all_.clear();
    }
    bool WaitFor(const std::function<bool(const std::vector<Received>&)>& pred, int timeoutMs) const {
        const auto end = Clock::now() + std::chrono::milliseconds(timeoutMs);
        while (Clock::now() < end) {
            if (pred(Snapshot())) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return pred(Snapshot());
    }

private:
    pmt::net::UdpSocket sock_;
    std::thread th_;
    std::atomic<bool> stop_{false};
    std::atomic<int> malformed_{0};
    mutable std::mutex m_;
    std::vector<Received> all_;
    std::vector<size_t> datagrams_;
};

// Snapshots assembled from the received frame/obj messages: seq -> (declared count, objects by trackId).
struct Snap {
    int64_t ts = 0;
    int32_t count = 0;
    std::map<int, pmt_object_t> objs;
    bool complete() const { return static_cast<int32_t>(objs.size()) == count; }
};
std::map<int64_t, Snap> Assemble(const std::vector<Received>& rx) {
    std::map<int64_t, Snap> out;
    int64_t cur = -1;
    for (const Received& r : rx) {
        int64_t seq, ts;
        int32_t n;
        if (pmt::service::proto::ParseFrame(r.msg, &seq, &ts, &n)) {
            cur = seq;
            out[seq].ts = ts;
            out[seq].count = n;
        } else if (r.msg.address == "/pm/v1/obj" && cur >= 0) {
            pmt_object_t o;
            if (pmt::service::proto::ParseObj(r.msg, &o)) out[cur].objs[o.trackId] = o;
        }
    }
    return out;
}
int64_t LastCompleteSeq(const std::map<int64_t, Snap>& s, int minObjects = 0) {
    for (auto it = s.rbegin(); it != s.rend(); ++it)
        if (it->second.complete() && it->second.count >= minObjects) return it->first;
    return -1;
}
bool HasAddress(const std::vector<Received>& rx, const char* a) {
    for (const auto& r : rx) if (r.msg.address == a) return true;
    return false;
}
int CountAddress(const std::vector<Received>& rx, const char* a) {
    int n = 0;
    for (const auto& r : rx) n += r.msg.address == a;
    return n;
}

// ---- in-process service ----
struct Running {
    Receiver rx;
    std::unique_ptr<Service> svc;
    std::thread th;
    std::atomic<int> exitCode{-1};
    pmt::net::UdpSocket tx;
    bool ready = false;

    explicit Running(ServiceOptions o) {
        o.oscOut = {"127.0.0.1", rx.port()};
        o.oscIn = {"127.0.0.1", 0};
        svc = std::make_unique<Service>(o);
        svc->SetQuiet(true);
        th = std::thread([this] { exitCode.store(svc->Run()); });
        ready = svc->WaitReady(120000);
        EXPECT_TRUE(tx.Open());
    }
    ~Running() {
        svc->RequestStop();
        th.join();
    }
    void SendRaw(const std::vector<uint8_t>& d) { tx.SendTo({"127.0.0.1", svc->oscInPort()}, d.data(), d.size()); }
    void Cmd(const std::string& c) {
        std::vector<uint8_t> d;
        pmt::osc::Encode(pmt::service::proto::MakeCmd(c), &d);
        SendRaw(d);
    }
    bool WaitCounters(const std::function<bool(const ServiceCounters&)>& p, int ms = 10000) {
        const auto end = Clock::now() + std::chrono::milliseconds(ms);
        while (Clock::now() < end) {
            if (p(svc->counters())) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return p(svc->counters());
    }
};

ServiceOptions BaseOptions(const std::string& session, bool loop = true) {
    ServiceOptions o;
    o.rigPath = World::Get().rigPath();
    o.catalogPath = World::Get().catalogPath();
    o.replayPath = session;
    o.loop = loop;
    o.statsIntervalMs = 100;
    o.helloIntervalMs = 500;
    return o;
}

// ---- child process ----
int RunProcess(const std::vector<std::string>& args, int timeoutMs, std::function<void()> whileRunning = nullptr) {
#ifdef _WIN32
    std::string cmd = "\"" PMTRACK_SERVICE_EXE "\"";
    for (const auto& a : args) cmd += " \"" + a + "\"";
    STARTUPINFOA si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    std::vector<char> c(cmd.begin(), cmd.end());
    c.push_back(0);
    if (!CreateProcessA(nullptr, c.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return -1000;
    if (whileRunning) whileRunning();
    const DWORD w = WaitForSingleObject(pi.hProcess, static_cast<DWORD>(timeoutMs));
    DWORD code = 0;
    if (w == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 99);
        code = 12345;
    } else {
        GetExitCodeProcess(pi.hProcess, &code);
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return static_cast<int>(code);
#else
    const pid_t pid = fork();
    if (pid == 0) {
        std::vector<char*> argv;
        std::string exe = PMTRACK_SERVICE_EXE;
        argv.push_back(exe.data());
        std::vector<std::string> copy = args;
        for (auto& a : copy) argv.push_back(a.data());
        argv.push_back(nullptr);
        execv(exe.c_str(), argv.data());
        _exit(127);
    }
    if (whileRunning) whileRunning();
    const auto end = Clock::now() + std::chrono::milliseconds(timeoutMs);
    int status = 0;
    while (Clock::now() < end) {
        if (waitpid(pid, &status, WNOHANG) == pid) return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    kill(pid, SIGKILL);
    waitpid(pid, &status, 0);
    return 12345;
#endif
}

} // namespace

// ============================ CLI, security, exit codes ============================

TEST(PMTrackServiceCli, ParsesAllFlags) {
    const char* argv[] = {"svc", "--rig", "r.json", "--catalog", "cat", "--replay", "sess", "--loop", "--osc-out", "127.0.0.1:9200",
                          "--osc-in", "localhost:9201", "--record", "rec", "--log-dir", "logs", "--allow-ip", "10.0.0.2,10.0.0.3"};
    ServiceOptions o;
    std::string err;
    ASSERT_EQ(ParseArgs(static_cast<int>(sizeof argv / sizeof argv[0]), argv, &o, &err), ParseOutcome::Run) << err;
    EXPECT_EQ(o.rigPath, "r.json");
    EXPECT_EQ(o.catalogPath, "cat");
    EXPECT_EQ(o.replayPath, "sess");
    EXPECT_TRUE(o.loop);
    EXPECT_EQ(o.oscOut.port, 9200);
    EXPECT_EQ(o.oscIn.ip, "127.0.0.1");
    EXPECT_EQ(o.oscIn.port, 9201);
    EXPECT_EQ(o.recordDir, "rec");
    EXPECT_EQ(o.logDir, "logs");
    ASSERT_EQ(o.allowIps.size(), 2u);
    ServiceOptions d;
    EXPECT_EQ(d.oscOut.ToString(), "127.0.0.1:9100");
    EXPECT_EQ(d.oscIn.ToString(), "127.0.0.1:9101");
}

TEST(PMTrackServiceCli, RejectsBadArguments) {
    auto parse = [](std::vector<const char*> a) {
        a.insert(a.begin(), "svc");
        ServiceOptions o;
        std::string err;
        return ParseArgs(static_cast<int>(a.size()), a.data(), &o, &err);
    };
    EXPECT_EQ(parse({"--bogus"}), ParseOutcome::Error);
    EXPECT_EQ(parse({"--rig"}), ParseOutcome::Error);
    EXPECT_EQ(parse({"--osc-out", "nonsense"}), ParseOutcome::Error);
    EXPECT_EQ(parse({"--osc-out", "example.com:9100"}), ParseOutcome::Error); // no DNS names
    EXPECT_EQ(parse({"--osc-out", "127.0.0.1:99999"}), ParseOutcome::Error);
    EXPECT_EQ(parse({"--osc-out", "127.0.0.1:0"}), ParseOutcome::Error);
    EXPECT_EQ(parse({"--allow-ip", "999.1.1.1"}), ParseOutcome::Error);
    EXPECT_EQ(parse({"--synthetic", "--replay", "x"}), ParseOutcome::Error);
    EXPECT_EQ(parse({"--loop"}), ParseOutcome::Error);
    EXPECT_EQ(parse({"--max-seconds", "abc"}), ParseOutcome::Error);
    EXPECT_EQ(parse({"--help"}), ParseOutcome::Help);
    EXPECT_EQ(parse({"--version"}), ParseOutcome::Version);
    EXPECT_EQ(parse({"--synthetic"}), ParseOutcome::Run);
}

TEST(PMTrackServiceSecurity, LoopbackOnlyByDefaultRemoteNeedsFlagAndAllowlist) {
    ServiceOptions o;
    EXPECT_TRUE(CheckSecurity(o)); // defaults: localhost
    o.oscOut = {"127.0.0.2", 9100};
    EXPECT_TRUE(CheckSecurity(o)); // whole 127/8 is loopback

    o.oscOut = {"192.168.1.20", 9100};
    EXPECT_FALSE(CheckSecurity(o)); // remote target without the flag
    o.allowRemote = true;
    EXPECT_FALSE(CheckSecurity(o)); // flag without an allowlist
    o.allowIps = {"192.168.1.99"};
    EXPECT_FALSE(CheckSecurity(o)); // target not in the allowlist
    o.allowIps.push_back("192.168.1.20");
    EXPECT_TRUE(CheckSecurity(o));

    ServiceOptions b; // non-loopback bind
    b.oscIn = {"0.0.0.0", 9101};
    EXPECT_FALSE(CheckSecurity(b));
    b.allowRemote = true;
    EXPECT_FALSE(CheckSecurity(b));
    b.allowIps = {"10.0.0.5"};
    EXPECT_TRUE(CheckSecurity(b));
    // The allowlist alone does not open anything.
    ServiceOptions c;
    c.allowIps = {"10.0.0.5"};
    c.oscOut = {"10.0.0.5", 9100};
    EXPECT_FALSE(CheckSecurity(c));

    // Source filtering of incoming datagrams.
    EXPECT_TRUE(SourceAllowed(ServiceOptions{}, "127.0.0.1"));
    EXPECT_FALSE(SourceAllowed(ServiceOptions{}, "10.0.0.5"));
    EXPECT_TRUE(SourceAllowed(b, "10.0.0.5"));
    EXPECT_FALSE(SourceAllowed(b, "10.0.0.6"));
    EXPECT_TRUE(pmt::net::IsLoopback("127.1.2.3"));
    EXPECT_FALSE(pmt::net::IsLoopback("128.0.0.1"));
    EXPECT_FALSE(pmt::net::IsLoopback("localhost")); // only literals reach this check
}

TEST(PMTrackServiceExit, SecurityViolationRefusesToStartWithCode3) {
    ServiceOptions o = BaseOptions(StaticSession());
    o.oscOut = {"203.0.113.7", 9100};
    Service s(o);
    s.SetQuiet(true);
    EXPECT_EQ(s.Run(), kExitSecurity);
}

TEST(PMTrackServiceExit, BadRigCatalogSourceAndPortMapToTheirCodes) {
    {   ServiceOptions o = BaseOptions(StaticSession());
        o.rigPath = "does-not-exist.json";
        o.oscIn = {"127.0.0.1", 0};
        Service s(o); s.SetQuiet(true);
        EXPECT_EQ(s.Run(), kExitRig); }
    {   ServiceOptions o = BaseOptions(StaticSession());
        o.catalogPath = "does-not-exist-dir";
        o.oscIn = {"127.0.0.1", 0};
        Service s(o); s.SetQuiet(true);
        EXPECT_EQ(s.Run(), kExitCatalog); }
    {   ServiceOptions o = BaseOptions("does-not-exist-session");
        o.oscIn = {"127.0.0.1", 0};
        Service s(o); s.SetQuiet(true);
        EXPECT_EQ(s.Run(), kExitSource); }
    {   // Live device with a plugin that does not exist: kExitSource, whatever is installed next to the
        // test binary (an empty source would open a real camera when PMTrackOak.dll is deployed).
        ServiceOptions o = BaseOptions("oak:plugin=definitely_not_a_real_plugin_xyz.dll");
        o.loop = false;
        o.oscIn = {"127.0.0.1", 0};
        Service s(o); s.SetQuiet(true);
        EXPECT_EQ(s.Run(), kExitSource); }
    {   pmt::net::UdpSocket hog; // the command port is taken
        ASSERT_TRUE(hog.Bind({"127.0.0.1", 0}));
        ServiceOptions o = BaseOptions(StaticSession());
        o.oscIn = {"127.0.0.1", hog.localPort()};
        Service s(o); s.SetQuiet(true);
        EXPECT_EQ(s.Run(), kExitSocket); }
}

TEST(PMTrackServiceExit, ChildProcessExitCodes) {
    EXPECT_EQ(RunProcess({"--help"}, 20000), kExitOk);
    EXPECT_EQ(RunProcess({"--bogus"}, 20000), kExitUsage);
    EXPECT_EQ(RunProcess({"--synthetic", "--osc-out", "192.0.2.1:9100"}, 20000), kExitSecurity);
    EXPECT_EQ(RunProcess({"--synthetic", "--rig", "nope.json", "--osc-in", "127.0.0.1:0"}, 20000), kExitRig);
    EXPECT_EQ(RunProcess({"--synthetic", "--max-seconds", "1", "--osc-in", "127.0.0.1:0", "--osc-out", "127.0.0.1:9"}, 30000), kExitOk);
}

// ============================ end to end ============================

TEST(PMTrackServiceE2E, InProcessUdpHelloFrameObjStatsMatchGroundTruth) {
    Running r(BaseOptions(StaticSession()));
    ASSERT_TRUE(r.ready);
    ASSERT_TRUE(r.rx.WaitFor([](const auto& rx) { return LastCompleteSeq(Assemble(rx), 2) >= 40 && HasAddress(rx, "/pm/v1/stats"); }, 60000));
    const auto rx = r.rx.Snapshot();
    EXPECT_EQ(r.rx.malformed(), 0);
    EXPECT_LE(r.rx.MaxDatagram(), 1400u);

    // hello first, with version / protocol 1 / rig id.
    ASSERT_FALSE(rx.empty());
    std::string ver, rig;
    int32_t proto = 0;
    ASSERT_TRUE(proto::ParseHello(rx[0].msg, &ver, &proto, &rig));
    EXPECT_EQ(ver, "0.1.0");
    EXPECT_EQ(proto, 1);
    EXPECT_EQ(rig, "sim-pooltable-8ft");
    // frame + objects: one bundle per snapshot (frame message, then its objects, one datagram).
    int bundles = 0;
    for (size_t i = 0; i + 1 < rx.size(); ++i)
        if (rx[i].msg.address == "/pm/v1/frame") {
            ++bundles;
            if (rx[i + 1].msg.address == "/pm/v1/obj")
                EXPECT_EQ(rx[i].datagramSize, rx[i + 1].datagramSize); // same datagram = same bundle
        }
    EXPECT_GE(bundles, 35);
    // Poses against the scenario's ground truth.
    const auto snaps = Assemble(rx);
    const int64_t seq = LastCompleteSeq(snaps, 2);
    ASSERT_GE(seq, 0);
    const Snap& sn = snaps.at(seq);
    ASSERT_EQ(sn.count, 2);
    const pmt::GlyphEntry* g = World::Get().catalog.FindGlyph(30);
    const pmt_object_t* card = nullptr;
    const pmt_object_t* book = nullptr;
    for (const auto& kv : sn.objs) (kv.second.cls == PMT_CLASS_CARD ? card : book) = &kv.second;
    ASSERT_TRUE(card && book);
    EXPECT_STREQ(card->typeId, g->typeId.c_str());
    EXPECT_EQ(card->instanceId, g->instance);
    EXPECT_EQ(card->team, g->team);
    EXPECT_NEAR(card->x_mm, -300, 1.0);
    EXPECT_NEAR(card->y_mm, 100, 1.0);
    EXPECT_LE(std::fabs(std::remainder(card->theta_deg - 20.0, 360.0)), 1.0);
    EXPECT_EQ(card->state, PMT_STATE_PLACED);
    EXPECT_STREQ(book->typeId, "book.generic");
    EXPECT_NEAR(book->x_mm, 250, 3.0);
    EXPECT_NEAR(book->y_mm, -150, 3.0);
    // stats at (test-accelerated) 1 Hz: exact tags, running, sensible numbers; health message too.
    pmt_stats_t st{};
    bool gotStats = false;
    for (const auto& m : rx)
        if (proto::ParseStats(m.msg, &st) && st.deviceState == 1 && st.seq > 0) gotStats = true;
    EXPECT_TRUE(gotStats);
    EXPECT_GT(st.perceptionMs, 0.0f);
    EXPECT_TRUE(HasAddress(rx, "/pm/v1/health"));
    {   // The additive status message (flag bits) accompanies the stats. Drift is never flagged on this scene; the load
        // flags depend on how busy the machine is (parallel ctest), so only the set of known bits is checked.
        bool gotStatus = false;
        for (const auto& m : rx) {
            int32_t flags = -1;
            if (proto::ParseStatus(m.msg, &flags)) {
                gotStatus = true;
                EXPECT_EQ(flags & PMT_STATS_FLAG_CALIB_DRIFT, 0);
                EXPECT_EQ(flags & ~(PMT_STATS_FLAG_CALIB_DRIFT | PMT_STATS_FLAG_LOW_DEPTH | PMT_STATS_FLAG_OVERLOAD), 0);
            }
        }
        EXPECT_TRUE(gotStatus);
    }
    // Counters: no inbound traffic yet.
    EXPECT_EQ(r.svc->counters().datagramsIn, 0);
    EXPECT_GE(r.svc->counters().snapshotsSent, 35);
}

TEST(PMTrackServiceE2E, ManyObjectsSplitIntoNumberedBundlesEachWithTheTotalCount) {
    // 18 cards on the table: more than one bundle per snapshot (types are catalogue ids 20..37 + others).
    Scenario s(World::Get());
    int placed = 0;
    for (int id = 0; id < 50 && placed < 18; ++id) {
        if (World::Get().catalog.FindGlyph(id) == nullptr) continue;
        s.AddCard(id, -900 + 110.0 * (placed % 9), -150 + 300.0 * (placed / 9), 0);
        ++placed;
    }
    ASSERT_GE(placed, 12) << "catalogue fixture should have at least 12 glyph ids";
    TempDir d("many");
    s.WriteSession((d.path / "s").string(), 45, 1);
    Running r(BaseOptions((d.path / "s").string()));
    ASSERT_TRUE(r.ready);
    ASSERT_TRUE(r.rx.WaitFor([&](const auto& rx) { return LastCompleteSeq(Assemble(rx), placed) >= 20; }, 90000));
    const auto rx = r.rx.Snapshot();
    EXPECT_LE(r.rx.MaxDatagram(), 1400u);
    // Every frame message of one seq announces the same TOTAL count.
    std::map<int64_t, std::set<int32_t>> counts;
    std::map<int64_t, int> frames;
    for (const auto& m : rx) {
        int64_t seq, ts;
        int32_t n;
        if (proto::ParseFrame(m.msg, &seq, &ts, &n)) { counts[seq].insert(n); ++frames[seq]; }
    }
    int multi = 0;
    for (auto& kv : counts) EXPECT_EQ(kv.second.size(), 1u);
    for (auto& kv : frames) multi += kv.second > 1;
    if (placed > 15) EXPECT_GT(multi, 0) << "more than 15 objects must split";
}

TEST(PMTrackServiceE2E, ChildProcessOnAReplaySendsAllMessageKinds) {
    Receiver rx;
    TempDir logs("childlog");
    const int code = RunProcess({"--rig", World::Get().rigPath(), "--catalog", World::Get().catalogPath(), "--replay", StaticSession(),
                                 "--osc-out", "127.0.0.1:" + std::to_string(rx.port()), "--osc-in", "127.0.0.1:0",
                                 "--stats-interval-ms", "200", "--exit-when-done", "--log-dir", (logs.path).string()},
                                120000);
    EXPECT_EQ(code, kExitOk);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const auto all = rx.Snapshot();
    EXPECT_TRUE(HasAddress(all, "/pm/v1/hello"));
    EXPECT_GE(CountAddress(all, "/pm/v1/frame"), 55); // 60 frames, real time, localhost (a few may be lost under load)
    EXPECT_TRUE(HasAddress(all, "/pm/v1/obj"));
    EXPECT_TRUE(HasAddress(all, "/pm/v1/stats"));
    const auto snaps = Assemble(all);
    const int64_t seq = LastCompleteSeq(snaps, 2);
    ASSERT_GE(seq, 0);
    for (const auto& kv : snaps.at(seq).objs) {
        if (kv.second.cls == PMT_CLASS_CARD) {
            EXPECT_NEAR(kv.second.x_mm, -300, 1.0);
            EXPECT_NEAR(kv.second.y_mm, 100, 1.0);
        }
    }
    // The rotating log file was written.
    int logFiles = 0;
    for (const auto& e : fs::directory_iterator(logs.path)) logFiles += e.path().filename().string().rfind("pmtrack-", 0) == 0;
    EXPECT_GE(logFiles, 1);
}

// ============================ commands ============================

TEST(PMTrackServiceCommands, ReleaseDeviceStopsTheSourceAndAcquireResumes) {
    Running r(BaseOptions(StaticSession()));
    ASSERT_TRUE(r.ready);
    ASSERT_TRUE(r.rx.WaitFor([](const auto& rx) { return LastCompleteSeq(Assemble(rx), 2) > 5; }, 60000));
    r.Cmd("release_device");
    ASSERT_TRUE(r.WaitCounters([](const ServiceCounters& c) { return c.commandsOk >= 1; }));
    // An empty frame goes out (receivers clear their objects) and stats report deviceState 0.
    ASSERT_TRUE(r.rx.WaitFor([](const auto& rx) {
        bool empty = false;
        pmt_stats_t st{};
        bool stopped = false;
        for (const auto& m : rx) {
            int64_t seq, ts;
            int32_t n;
            if (proto::ParseFrame(m.msg, &seq, &ts, &n) && n == 0) empty = true;
            if (empty && proto::ParseStats(m.msg, &st) && st.deviceState == 0) stopped = true;
        }
        return empty && stopped;
    }, 15000));
    // No more snapshots while released.
    r.rx.Clear();
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    EXPECT_EQ(CountAddress(r.rx.Snapshot(), "/pm/v1/obj"), 0);
    EXPECT_TRUE(HasAddress(r.rx.Snapshot(), "/pm/v1/stats")) << "heartbeat continues";
    r.Cmd("acquire_device");
    ASSERT_TRUE(r.rx.WaitFor([](const auto& rx) { return CountAddress(rx, "/pm/v1/obj") > 4; }, 60000));
    EXPECT_EQ(r.svc->counters().commandsFailed, 0);
}

TEST(PMTrackServiceCommands, ReloadRigWithABadFileKeepsRunningAndRecoversAfterARepair) {
    TempDir d("reload");
    const std::string rig = (d.path / "rig.json").string();
    fs::copy_file(World::Get().rigPath(), rig);
    ServiceOptions o = BaseOptions(StaticSession());
    o.rigPath = rig;
    Running r(o);
    ASSERT_TRUE(r.ready);
    ASSERT_TRUE(r.rx.WaitFor([](const auto& rx) { return LastCompleteSeq(Assemble(rx), 2) > 5; }, 60000));
    { std::ofstream(rig, std::ios::trunc) << "{ broken"; }
    r.Cmd("reload_rig");
    ASSERT_TRUE(r.WaitCounters([](const ServiceCounters& c) { return c.commandsFailed >= 1; }));
    // Still tracking: new snapshots keep arriving, and the objects are intact.
    const int64_t before = LastCompleteSeq(Assemble(r.rx.Snapshot()), 2);
    ASSERT_TRUE(r.rx.WaitFor([&](const auto& rx) { return LastCompleteSeq(Assemble(rx), 2) > before + 10; }, 30000));
    EXPECT_EQ(r.exitCode.load(), -1) << "service must still be running";
    fs::copy_file(World::Get().rigPath(), rig, fs::copy_options::overwrite_existing);
    r.Cmd("reload_rig");
    ASSERT_TRUE(r.WaitCounters([](const ServiceCounters& c) { return c.commandsOk >= 1; }));
    const int64_t mid = LastCompleteSeq(Assemble(r.rx.Snapshot()), 2);
    ASSERT_TRUE(r.rx.WaitFor([&](const auto& rx) { return LastCompleteSeq(Assemble(rx), 2) > mid + 10; }, 60000)); // depth path rebuilt
}

TEST(PMTrackServiceCommands, ReloadCatalogAndRecordStartStop) {
    TempDir d("rec");
    ServiceOptions o = BaseOptions(StaticSession());
    o.recordDir = (d.path / "rec").string();
    Running r(o);
    ASSERT_TRUE(r.ready);
    r.Cmd("reload_catalog");
    ASSERT_TRUE(r.WaitCounters([](const ServiceCounters& c) { return c.commandsOk >= 1; }));
    ASSERT_TRUE(r.rx.WaitFor([](const auto& rx) { return LastCompleteSeq(Assemble(rx), 2) > 5; }, 60000));
    // --record started a session at launch; record_stop finishes it, record_start opens a second one.
    r.Cmd("record_stop");
    ASSERT_TRUE(r.WaitCounters([](const ServiceCounters& c) { return c.commandsOk >= 2; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(1100)); // session folders are named by the second
    r.Cmd("record_start");
    ASSERT_TRUE(r.WaitCounters([](const ServiceCounters& c) { return c.commandsOk >= 3; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    r.Cmd("record_stop");
    ASSERT_TRUE(r.WaitCounters([](const ServiceCounters& c) { return c.commandsOk >= 4; }));
    int sessions = 0;
    for (const auto& e : fs::directory_iterator(d.path / "rec"))
        if (fs::exists(e.path() / "index.json")) ++sessions;
    EXPECT_EQ(sessions, 2);
    EXPECT_EQ(r.svc->counters().commandsFailed, 0);
}

TEST(PMTrackServiceCommands, RecordStartWithoutARecordDirIsRejected) {
    Running r(BaseOptions(StaticSession()));
    ASSERT_TRUE(r.ready);
    r.Cmd("record_start");
    ASSERT_TRUE(r.WaitCounters([](const ServiceCounters& c) { return c.commandsFailed >= 1; }));
}

TEST(PMTrackServiceCommands, HealthCommandReportsDriftOfShiftedCornerMarkers) {
    Scenario s(World::Get());
    const auto& e = World::Get().rig->profile.cornerMarkersMm;
    for (int i = 0; i < 4; ++i) s.AddCard(46 + i, e[static_cast<size_t>(i)].x + 5.0, e[static_cast<size_t>(i)].y, 0);
    TempDir d("health");
    s.WriteSession((d.path / "s").string(), 45, 1);
    ServiceOptions o = BaseOptions((d.path / "s").string());
    Running r(o);
    ASSERT_TRUE(r.ready);
    ASSERT_TRUE(r.rx.WaitFor([](const auto& rx) { return CountAddress(rx, "/pm/v1/frame") > 20; }, 60000));
    r.rx.Clear();
    r.Cmd("health");
    float drift = 0;
    int32_t flag = 0;
    ASSERT_TRUE(r.rx.WaitFor([&](const auto& rx) {
        for (const auto& m : rx)
            if (proto::ParseHealth(m.msg, &drift, &flag) && flag == 1) return true;
        return false;
    }, 15000));
    EXPECT_NEAR(drift, 5.0f, 0.5f);
    // And it shows up in the periodic stats cycle as well.
    EXPECT_GE(CountAddress(r.rx.Snapshot(), "/pm/v1/health"), 1);
    // The corner markers never became objects.
    EXPECT_EQ(CountAddress(r.rx.Snapshot(), "/pm/v1/obj"), 0);
}

// ============================ validation of hostile input ============================

TEST(PMTrackServiceValidation, InvalidInputIsLoggedDroppedAndNeverExecuted) {
    Running r(BaseOptions(StaticSession()));
    ASSERT_TRUE(r.ready);
    using pmt::osc::Arg;
    auto send = [&](const pmt::osc::Message& m) {
        std::vector<uint8_t> d;
        ASSERT_TRUE(pmt::osc::Encode(m, &d));
        r.SendRaw(d);
    };
    int64_t expectedDrops = 0;
    send({"/pm/v1/unknown", {Arg::Str("health")}});          ++expectedDrops; // unknown address
    send({"/pm/v1/cmd", {Arg::Int(1)}});                     ++expectedDrops; // wrong type tag
    send({"/pm/v1/cmd", {Arg::Str("health"), Arg::Int(1)}}); ++expectedDrops; // extra argument
    send({"/pm/v1/cmd", {}});                                ++expectedDrops; // missing argument
    send({"/pm/v1/cmd", {Arg::Str("format_disk")}});         ++expectedDrops; // unknown command
    send({"/pm/v1/cmd", {Arg::Str("HEALTH")}});              ++expectedDrops; // syntax: lower case only
    send({"/pm/v1/cmd", {Arg::Str("../../etc")}});           ++expectedDrops;
    send({"/pm/v1/cmd", {Arg::Str(std::string(200, 'a'))}}); ++expectedDrops; // too long
    r.SendRaw({1, 2, 3});                                    ++expectedDrops; // garbage
    r.SendRaw(std::vector<uint8_t>(1500, 'x'));              ++expectedDrops; // oversize datagram (> 1400 B)
    r.SendRaw(std::vector<uint8_t>(1401, 0));                ++expectedDrops;
    ASSERT_TRUE(r.WaitCounters([&](const ServiceCounters& c) { return c.datagramsDropped >= expectedDrops; }));
    const ServiceCounters c = r.svc->counters();
    EXPECT_EQ(c.commandsOk, 0);
    EXPECT_EQ(c.commandsFailed, 0);
    // Still alive and answering.
    r.Cmd("health");
    ASSERT_TRUE(r.WaitCounters([](const ServiceCounters& k) { return k.commandsOk + k.commandsFailed >= 1; }));
    EXPECT_EQ(r.exitCode.load(), -1);
}

TEST(PMTrackServiceValidation, CommandsAreRateLimited) {
    Running r(BaseOptions(StaticSession()));
    ASSERT_TRUE(r.ready);
    for (int i = 0; i < 200; ++i) r.Cmd("health");
    ASSERT_TRUE(r.WaitCounters([](const ServiceCounters& c) { return c.datagramsIn >= 150; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const ServiceCounters c = r.svc->counters();
    EXPECT_LE(c.commandsOk + c.commandsFailed, 60); // burst of 20 plus refill: nowhere near 200
    EXPECT_GT(c.datagramsDropped, 100);
}

TEST(PMTrackServiceFuzz, ThreeThousandHostileDatagramsDoNotHarmALiveService) {
    Running r(BaseOptions(StaticSession()));
    ASSERT_TRUE(r.ready);
    std::mt19937 rng(1234);
    std::vector<uint8_t> valid;
    pmt::osc::Encode(proto::MakeCmd("health"), &valid);
    for (int i = 0; i < 3000; ++i) {
        std::vector<uint8_t> d;
        if (i % 3 == 0) {
            d.resize(rng() % 1500);
            for (auto& b : d) b = static_cast<uint8_t>(rng());
        } else {
            d = valid;
            for (int k = 0; k < 3; ++k) d[rng() % d.size()] ^= static_cast<uint8_t>(1u << (rng() % 8));
            if (i % 7 == 0) d.resize(rng() % d.size());
        }
        r.SendRaw(d);
        if (i % 200 == 199) std::this_thread::sleep_for(std::chrono::milliseconds(20)); // do not overflow the socket buffer
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    EXPECT_EQ(r.exitCode.load(), -1);
    // Snapshots and stats still flow after the barrage.
    r.rx.Clear();
    EXPECT_TRUE(r.rx.WaitFor([](const auto& rx) { return HasAddress(rx, "/pm/v1/stats") && CountAddress(rx, "/pm/v1/frame") > 5; }, 30000));
    EXPECT_GT(r.svc->counters().datagramsIn, 500);
}

// Manual helper (not run by default): writes a ~20 s demo session (cards placed, slid, occluded and lifted, a book
// placed, slid, occluded and lifted, corner markers in place) to $PMTRACK_DEMO_SESSION_DIR for
//   PMTrackService --replay <dir> --loop ...
//   pmtrack_tests --gtest_also_run_disabled_tests --gtest_filter=*WriteDemoServiceSession
TEST(PMTrackServiceDemo, DISABLED_WriteDemoServiceSession) {
    std::string out;
#ifdef _WIN32
    char* dir = nullptr;
    size_t len = 0;
    ASSERT_EQ(_dupenv_s(&dir, &len, "PMTRACK_DEMO_SESSION_DIR"), 0);
    ASSERT_NE(dir, nullptr) << "set PMTRACK_DEMO_SESSION_DIR";
    out = dir;
    free(dir);
#else
    const char* dir = std::getenv("PMTRACK_DEMO_SESSION_DIR");
    ASSERT_NE(dir, nullptr) << "set PMTRACK_DEMO_SESSION_DIR";
    out = dir;
#endif
    Scenario s(World::Get());
    const auto& e = World::Get().rig->profile.cornerMarkersMm;
    for (int i = 0; i < 4; ++i) s.AddCard(46 + i, e[static_cast<size_t>(i)].x, e[static_cast<size_t>(i)].y, 0); // rig markers: drift 0
    const int book = s.AddBook(-400, -200, 10);          // placed at 1 s, slid 6..8 s, under the arm 11.5..13.5 s, lifted at 17 s
    s.Visible(book, 1.0, 17.0).MoveTo(book, 6.0, 8.0, -100, 150, 40);
    const int target = s.AddCard(20, 300, -250, 15);     // target glyph: placed at 2 s, slid 7..8.5 s, stays
    s.Visible(target, 2.0).MoveTo(target, 7.0, 8.5, 350, 150, 60);
    const int fuel = s.AddCard(25, 700, 200, -30);       // fuel glyph: placed at 3 s, lifted at 15 s
    s.Visible(fuel, 3.0, 15.0);
    const int ammo = s.AddCard(30, 0, -350, 90);         // ammo glyph: placed at 5 s, under the arm 9..11 s, slid 14..15.5 s
    s.Visible(ammo, 5.0).MoveTo(ammo, 14.0, 15.5, -500, 300, 0);
    const int arm1 = s.AddArm(1300, -350, 0);            // pass 1: sweeps over the ammo card
    s.Visible(arm1, 8.5, 11.5).MoveTo(arm1, 8.5, 9.5, 0, -350, 0).MoveTo(arm1, 10.5, 11.5, 1300, -350, 0);
    const int arm2 = s.AddArm(-1300, 150, 0);            // pass 2: sweeps over the book
    s.Visible(arm2, 11.5, 14.0).MoveTo(arm2, 11.5, 12.3, -100, 150, 0).MoveTo(arm2, 13.0, 14.0, -1300, 150, 0);
    s.WriteSession(out, 600, 1);                         // 20 s at 30 fps
}

// M7-03: forced perception overload on a real replay. Glyph detection is skipped on every second frame, the
// flag is raised and the objects are still tracked (the book and the card stay in the snapshot).
TEST(PMTrackOverload, ForcedOverloadSkipsGlyphDetectionHalfTheTimeAndKeepsTracking) {
    pmt_config_t cfg{};
    pmt_config_default(&cfg);
    std::snprintf(cfg.rigProfilePath, sizeof cfg.rigProfilePath, "%s", World::Get().rigPath().c_str());
    std::snprintf(cfg.cataloguePath, sizeof cfg.cataloguePath, "%s", World::Get().catalogPath().c_str());
    std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "%s", StaticSession().c_str()); // timed replay: a fast replay is offline and never degrades
    pmt::TrackerCore core(cfg);
    pmt::HealthConfig hc;
    hc.overloadBudgetMs = 0.0001; // everything is "too slow"
    hc.evalEveryFrames = 5;
    hc.minSamples = 10;
    hc.minDwellFrames = 100000;
    core.SetHealthConfig(hc);
    pmt_status_t st = PMT_OK;
    ASSERT_TRUE(core.Init(&st));
    ASSERT_TRUE(core.Start(&st));
    const auto t0 = Clock::now();
    pmt::StatsReport rep;
    while (Clock::now() - t0 < std::chrono::seconds(60)) {
        rep = core.Stats();
        if (rep.deviceState == 2)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ASSERT_EQ(rep.deviceState, 2) << "replay did not finish";
    EXPECT_NE(rep.calibFlags & PMT_STATS_FLAG_OVERLOAD, 0);
    EXPECT_GT(core.cardFramesSkipped(), 10);
    EXPECT_LT(core.cardFramesSkipped(), 60); // never more than every second frame of the 60
    // Tracking survived: the latest snapshot still holds the card and the book.
    pmt_object_t objs[16];
    int32_t n = 0;
    int64_t seq = 0, ts = 0;
    ASSERT_TRUE(core.snapshots().Read(objs, 16, &n, &seq, &ts));
    EXPECT_EQ(n, 2);
    core.Stop();
}

// Offline (fast, lossless) replay must be deterministic whatever the machine load: the overload degrade is off.
TEST(PMTrackOverload, FastReplayNeverDegrades) {
    pmt_config_t cfg{};
    pmt_config_default(&cfg);
    std::snprintf(cfg.rigProfilePath, sizeof cfg.rigProfilePath, "%s", World::Get().rigPath().c_str());
    std::snprintf(cfg.cataloguePath, sizeof cfg.cataloguePath, "%s", World::Get().catalogPath().c_str());
    std::snprintf(cfg.replayPath, sizeof cfg.replayPath, "%s?fast", StaticSession().c_str());
    pmt::TrackerCore core(cfg);
    pmt::HealthConfig hc;
    hc.overloadBudgetMs = 0.0001; // would trigger immediately on a live source
    hc.evalEveryFrames = 5;
    hc.minSamples = 10;
    core.SetHealthConfig(hc);
    pmt_status_t st = PMT_OK;
    ASSERT_TRUE(core.Init(&st));
    ASSERT_TRUE(core.Start(&st));
    const auto t0 = Clock::now();
    pmt::StatsReport rep;
    while (Clock::now() - t0 < std::chrono::seconds(60)) {
        rep = core.Stats();
        if (rep.deviceState == 2)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ASSERT_EQ(rep.deviceState, 2);
    EXPECT_EQ(rep.calibFlags & PMT_STATS_FLAG_OVERLOAD, 0);
    EXPECT_EQ(core.cardFramesSkipped(), 0);
    core.Stop();
}
