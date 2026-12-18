/**
 * @file OakFrameSource.cpp
 * @brief Live OAK frame source: plugin loading, watchdog, reconnect with backoff (M2-01).
 */
#include "PMTrack/Device/OakFrameSource.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#include "PMTrack/Core/Log.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace pmt {

namespace {

constexpr int32_t kReadSliceMs = 50; // Read() polls the plugin in slices so Close() is prompt.

bool ParseInt(const std::string& v, int32_t* out) {
    if (v.empty())
        return false;
    char* end = nullptr;
    const long x = std::strtol(v.c_str(), &end, 10);
    if (end == v.c_str() || *end != '\0' || x < -1000000L || x > 1000000L)
        return false;
    *out = static_cast<int32_t>(x);
    return true;
}

bool ParseFloat(const std::string& v, float* out) {
    if (v.empty())
        return false;
    char* end = nullptr;
    const double x = std::strtod(v.c_str(), &end);
    if (end == v.c_str() || *end != '\0' || x < 0.0 || x > 1.0)
        return false;
    *out = static_cast<float>(x);
    return true;
}

std::vector<std::string> Split(const std::string& s, char sep) {
    std::vector<std::string> parts;
    size_t start = 0;
    for (;;) {
        const size_t p = s.find(sep, start);
        parts.push_back(s.substr(start, p == std::string::npos ? std::string::npos : p - start));
        if (p == std::string::npos)
            break;
        start = p + 1;
    }
    return parts;
}

#if defined(_WIN32)
using ModuleHandle = HMODULE;
ModuleHandle LoadModule(const std::string& p) { return ::LoadLibraryA(p.c_str()); }
void* Symbol(ModuleHandle m, const char* n) {
    return reinterpret_cast<void*>(::GetProcAddress(m, n));
}
constexpr const char* kDefaultPlugin = "PMTrackOak.dll";
#else
using ModuleHandle = void*;
ModuleHandle LoadModule(const std::string& p) { return ::dlopen(p.c_str(), RTLD_NOW | RTLD_LOCAL); }
void* Symbol(ModuleHandle m, const char* n) { return ::dlsym(m, n); }
#if defined(__APPLE__)
constexpr const char* kDefaultPlugin = "libPMTrackOak.dylib";
#else
constexpr const char* kDefaultPlugin = "libPMTrackOak.so";
#endif
#endif

} // namespace

Result OakOptions::Parse(const std::string& spec, OakOptions* out) {
    OakOptions o;
    std::string body = spec;
    if (body.compare(0, 4, "oak:") == 0)
        body = body.substr(4);
    else if (!body.empty() && body != "oak")
        return Result::Fail("not an oak spec: " + spec);
    if (body == "oak")
        body.clear();
    if (!body.empty()) {
        for (const std::string& kv : Split(body, ',')) {
            if (kv.empty())
                continue;
            const size_t eq = kv.find('=');
            if (eq == std::string::npos)
                return Result::Fail("oak option without value: " + kv);
            const std::string k = kv.substr(0, eq), v = kv.substr(eq + 1);
            bool ok = true;
            if (k == "fps")
                ok = ParseInt(v, &o.fps) && o.fps >= 1 && o.fps <= 120;
            else if (k == "exp")
                ok = ParseInt(v, &o.exposureUs) && o.exposureUs >= 0 && o.exposureUs <= 1000000;
            else if (k == "iso")
                ok = ParseInt(v, &o.iso) && o.iso >= 100 && o.iso <= 1600;
            else if (k == "dot")
                ok = ParseFloat(v, &o.dotIntensity);
            else if (k == "flood")
                ok = ParseFloat(v, &o.floodIntensity);
            else if (k == "mains")
                ok = ParseInt(v, &o.mainsHz) && (o.mainsHz == 0 || o.mainsHz == 50 || o.mainsHz == 60);
            else if (k == "median")
                ok = ParseInt(v, &o.median) && (o.median == 0 || o.median == 3 || o.median == 5 || o.median == 7);
            else if (k == "lrcheck")
                ok = ParseInt(v, &o.lrCheck) && (o.lrCheck == 0 || o.lrCheck == 1);
            else if (k == "post")
                ok = ParseInt(v, &o.postFilters) && (o.postFilters == 0 || o.postFilters == 1);
            else if (k == "retries")
                ok = ParseInt(v, &o.retries) && o.retries >= 0;
            else if (k == "plugin")
                o.plugin = v;
            else
                return Result::Fail("unknown oak option: " + k);
            if (!ok)
                return Result::Fail("bad value for oak option " + k + ": " + v);
        }
    }
    *out = std::move(o);
    return Result::Ok();
}

OakFrameSource::ApiLoader OakFrameSource::DefaultLoader() {
    return [](const std::string& pluginPath, pmt_oak_api_t* api) -> Result {
        const std::string path = pluginPath.empty() ? std::string(kDefaultPlugin) : pluginPath;
        // The module stays loaded for the life of the process (the table holds raw function pointers).
        ModuleHandle m = LoadModule(path);
        if (m == nullptr)
            return Result::Fail("cannot load the OAK plugin '" + path +
                                "' (build it with -DPMTRACK_BUILD_OAK_PLUGIN=ON and put it next to the "
                                "executable, or give plugin=<path>)");
        auto fn = [&](const char* name) { return Symbol(m, name); };
        // Function-pointer casts from void* are the documented dlsym/GetProcAddress pattern.
        api->abi_version = reinterpret_cast<int32_t (*)(void)>(fn("pmt_oak_abi_version"));
        api->open = reinterpret_cast<decltype(api->open)>(fn("pmt_oak_open"));
        api->read = reinterpret_cast<decltype(api->read)>(fn("pmt_oak_read"));
        api->last_error = reinterpret_cast<decltype(api->last_error)>(fn("pmt_oak_last_error"));
        api->close = reinterpret_cast<decltype(api->close)>(fn("pmt_oak_close"));
        if (!api->abi_version || !api->open || !api->read || !api->last_error || !api->close)
            return Result::Fail("'" + path + "' is not a PMTrack OAK plugin (missing exports)");
        return Result::Ok();
    };
}

OakFrameSource::OakFrameSource(OakOptions opt, ApiLoader loader)
    : opt_(std::move(opt)), loader_(std::move(loader)) {}

OakFrameSource::~OakFrameSource() { CloseDevice(); }

Result OakFrameSource::Open() {
    closed_.store(false);
    failed_.store(false);
    if (!apiLoaded_) {
        Result r = loader_(opt_.plugin, &api_);
        if (!r)
            return r;
        if (api_.abi_version() != PMT_OAK_ABI_VERSION)
            return Result::Fail("OAK plugin ABI version " + std::to_string(api_.abi_version()) +
                                " does not match " + std::to_string(PMT_OAK_ABI_VERSION));
        apiLoaded_ = true;
    }
    Result r = OpenDevice();
    if (!r)
        return r;
    lost_ = false;
    seq_ = 0;
    return Result::Ok();
}

Result OakFrameSource::OpenDevice() {
    pmt_oak_open_t cfg{};
    cfg.structSize = static_cast<int32_t>(sizeof cfg);
    cfg.fps = opt_.fps;
    cfg.exposureUs = opt_.exposureUs;
    cfg.iso = opt_.iso;
    cfg.dotIntensity = opt_.dotIntensity;
    cfg.floodIntensity = opt_.floodIntensity;
    cfg.mainsHz = opt_.mainsHz;
    cfg.median = opt_.median;
    cfg.lrCheck = opt_.lrCheck;
    cfg.postFilters = opt_.postFilters;
    char err[256] = {0};
    void* h = nullptr;
    int32_t w = 0, hh = 0;
    if (api_.open(&cfg, &h, &w, &hh, err, static_cast<int32_t>(sizeof err)) != 0 || h == nullptr) {
        err[sizeof err - 1] = '\0';
        return Result::Fail(err[0] != '\0' ? std::string(err) : std::string("device open failed"));
    }
    if (width_ != 0 && (w != width_ || hh != height_)) {
        api_.close(h);
        return Result::Fail("device frame size changed after reconnect (" + std::to_string(w) + "x" +
                            std::to_string(hh) + " vs " + std::to_string(width_) + "x" +
                            std::to_string(height_) + ")");
    }
    if (w <= 0 || hh <= 0) {
        api_.close(h);
        return Result::Fail("device reported an invalid frame size");
    }
    dev_ = h;
    width_ = w;
    height_ = hh;
    lastSeq_ = -1;
    return Result::Ok();
}

void OakFrameSource::CloseDevice() noexcept {
    if (dev_ != nullptr && apiLoaded_) {
        api_.close(dev_);
    }
    dev_ = nullptr;
}

void OakFrameSource::Close() noexcept { closed_.store(true, std::memory_order_release); }

bool OakFrameSource::SleepUnlessClosed(int32_t ms) const {
    int32_t left = ms;
    while (left > 0 && !closed_.load(std::memory_order_acquire)) {
        const int32_t s = std::min(left, kReadSliceMs);
        std::this_thread::sleep_for(std::chrono::milliseconds(s));
        left -= s;
    }
    return !closed_.load(std::memory_order_acquire);
}

void OakFrameSource::SetLost(bool lost) {
    if (lost_ == lost)
        return;
    lost_ = lost;
    if (listener_)
        listener_(lost);
}

bool OakFrameSource::Read(Frame& out) {
    while (!closed_.load(std::memory_order_acquire)) {
        if (dev_ == nullptr) {
            // Reconnect: wait the current backoff, then try once.
            if (!SleepUnlessClosed(backoffMs_))
                break;
            Result r = OpenDevice();
            if (!r) {
                ++failedAttempts_;
                if (log::Enabled(pmsdk::LogLevel::Warn))
                    log::Warn("OAK reconnect attempt " + std::to_string(failedAttempts_) + " failed: " +
                              r.message);
                if (opt_.retries > 0 && failedAttempts_ >= opt_.retries) {
                    failed_.store(true, std::memory_order_release);
                    return false;
                }
                backoffMs_ = std::min(std::max(backoffMs_ * 2, opt_.backoffStartMs), opt_.backoffMaxMs);
                continue;
            }
            failedAttempts_ = 0;
            reconnects_.fetch_add(1, std::memory_order_relaxed);
            if (log::Enabled(pmsdk::LogLevel::Info))
                log::Info("OAK device reconnected");
            SetLost(false);
        }

        // Wait for a frame; no frame for watchdogMs (or an explicit LOST) means the link is gone.
        const int64_t startUs = SteadyNowUs();
        bool lost = false;
        while (!closed_.load(std::memory_order_acquire)) {
            int32_t hasIr = 0;
            int64_t devTs = 0, hostTs = 0, devSeq = 0;
            const int32_t rc = api_.read(dev_, out.depthMm.data(), out.ir.data(), &hasIr, &devTs,
                                         &hostTs, &devSeq, kReadSliceMs);
            if (rc == PMT_OAK_FRAME) {
                if (lastSeq_ >= 0 && devSeq > lastSeq_ + 1)
                    drops_.fetch_add(devSeq - lastSeq_ - 1, std::memory_order_relaxed);
                lastSeq_ = devSeq;
                out.seq = ++seq_;
                out.deviceTimestampUs = devTs;
                out.hostTimestampUs = hostTs != 0 ? hostTs : SteadyNowUs();
                out.width = width_;
                out.height = height_;
                out.hasDepth = true;
                out.hasIr = hasIr != 0;
                backoffMs_ = 0;
                return true;
            }
            if (rc == PMT_OAK_LOST) {
                lost = true;
                break;
            }
            if (SteadyNowUs() - startUs >= static_cast<int64_t>(opt_.watchdogMs) * 1000) {
                lost = true;
                break;
            }
        }
        if (lost && !closed_.load(std::memory_order_acquire)) {
            if (log::Enabled(pmsdk::LogLevel::Error)) {
                const char* e = (dev_ != nullptr) ? api_.last_error(dev_) : nullptr;
                log::Error(std::string("OAK link lost") + ((e != nullptr && e[0] != '\0') ? ": " : "") +
                           ((e != nullptr) ? e : ""));
            }
            CloseDevice();
            SetLost(true);
            backoffMs_ = opt_.backoffStartMs;
        }
    }
    return false;
}

std::string OakFrameSource::Describe() const {
    return "oak " + std::to_string(width_) + "x" + std::to_string(height_) + " @" +
           std::to_string(opt_.fps) + " fps (exposure " +
           (opt_.exposureUs > 0 ? std::to_string(opt_.exposureUs) + " us" : std::string("auto")) + ")";
}

} // namespace pmt
