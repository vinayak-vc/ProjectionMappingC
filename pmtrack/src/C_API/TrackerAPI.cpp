/**
 * @file TrackerAPI.cpp
 * @brief Implementation of the PMTrackSDK C-API. Contains all exceptions at the boundary (D-006).
 */
#include "PMTrack/C_API/TrackerAPI.h"

#include <cstring>
#include <memory>
#include <new>
#include <string>

#include "PMTrack/Core/Log.h"
#include "PMTrack/Core/Version.h"
#include "PMTrack/Pipeline/TrackerCore.h"

struct pmt_tracker_t {
    explicit pmt_tracker_t(const pmt_config_t& cfg) : core(cfg) {}
    pmt::TrackerCore core;
};

namespace {

thread_local std::string g_lastError;

void SetError(const char* message) noexcept {
    try {
        g_lastError = (message != nullptr) ? message : "";
    } catch (...) {
        // Out of memory while recording the message: keep the previous one rather than throw.
    }
}

/// Bounded copy that always NUL-terminates (truncates if needed). cap must be > 0.
void CopyString(char* dst, size_t cap, const char* src) noexcept {
    size_t n = 0;
    while (n + 1 < cap && src[n] != '\0') {
        dst[n] = src[n];
        ++n;
    }
    std::memset(dst + n, 0, cap - n);
}

bool IsTerminated(const char* s, size_t cap) noexcept { return std::memchr(s, '\0', cap) != nullptr; }

/// Returns nullptr when valid, else a static error message.
const char* ValidateConfig(const pmt_config_t& c) noexcept {
    if (!IsTerminated(c.rigProfilePath, sizeof c.rigProfilePath)) return "rigProfilePath is not NUL-terminated";
    if (!IsTerminated(c.cataloguePath, sizeof c.cataloguePath)) return "cataloguePath is not NUL-terminated";
    if (!IsTerminated(c.replayPath, sizeof c.replayPath)) return "replayPath is not NUL-terminated";
    if (!IsTerminated(c.oscOutHost, sizeof c.oscOutHost)) return "oscOutHost is not NUL-terminated";
    if (c.oscOutPort < 0 || c.oscOutPort > 65535) return "oscOutPort must be in 0..65535";
    if (c.oscOutHost[0] != '\0' && c.oscOutPort == 0) return "oscOutPort must be set when oscOutHost is set";
    return nullptr;
}

/// Contains any exception at the C boundary (D-006).
template <class F>
pmt_status_t Guard(F&& f) noexcept {
    try {
        return f();
    } catch (...) {
        return PMT_ERROR_UNKNOWN;
    }
}

} // namespace

extern "C" {

PMTRACK_API void pmt_get_version(int* major, int* minor, int* patch) {
    if (major != nullptr) *major = PMTRACK_VERSION_MAJOR;
    if (minor != nullptr) *minor = PMTRACK_VERSION_MINOR;
    if (patch != nullptr) *patch = PMTRACK_VERSION_PATCH;
}

PMTRACK_API const char* pmt_get_last_error(void) { return g_lastError.c_str(); }

PMTRACK_API void pmt_config_default(pmt_config_t* cfg) {
    if (cfg == nullptr) return;
    std::memset(cfg, 0, sizeof *cfg);
    CopyString(cfg->oscOutHost, sizeof cfg->oscOutHost, "127.0.0.1");
    cfg->oscOutPort = 9100;
}

PMTRACK_API pmt_tracker_t* pmt_tracker_create(const pmt_config_t* cfg) {
    try {
        if (cfg == nullptr) {
            SetError("pmt_tracker_create: cfg is null");
            return nullptr;
        }
        if (const char* err = ValidateConfig(*cfg)) {
            SetError((std::string("pmt_tracker_create: ") + err).c_str());
            return nullptr;
        }
        std::unique_ptr<pmt_tracker_t> t(new pmt_tracker_t(*cfg));
        pmt_status_t status = PMT_OK;
        const pmt::Result r = t->core.Init(&status);
        if (!r) {
            SetError(("pmt_tracker_create: " + r.message).c_str());
            return nullptr;
        }
        return t.release();
    } catch (...) {
        SetError("pmt_tracker_create: allocation failed");
        return nullptr;
    }
}

PMTRACK_API void pmt_tracker_destroy(pmt_tracker_t* t) { delete t; }

PMTRACK_API pmt_status_t pmt_tracker_start(pmt_tracker_t* t) {
    return Guard([&]() -> pmt_status_t {
        if (t == nullptr) { SetError("pmt_tracker_start: null handle"); return PMT_ERROR_INVALID_HANDLE; }
        pmt_status_t status = PMT_OK;
        const pmt::Result r = t->core.Start(&status);
        if (!r) {
            SetError(("pmt_tracker_start: " + r.message).c_str());
            return status;
        }
        return PMT_OK;
    });
}

PMTRACK_API pmt_status_t pmt_tracker_stop(pmt_tracker_t* t) {
    return Guard([&]() -> pmt_status_t {
        if (t == nullptr) { SetError("pmt_tracker_stop: null handle"); return PMT_ERROR_INVALID_HANDLE; }
        t->core.Stop();
        return PMT_OK;
    });
}

PMTRACK_API pmt_status_t pmt_record_start(pmt_tracker_t* t, const char* dir) {
    return Guard([&]() -> pmt_status_t {
        if (t == nullptr) { SetError("pmt_record_start: null handle"); return PMT_ERROR_INVALID_HANDLE; }
        if (dir == nullptr || dir[0] == '\0') { SetError("pmt_record_start: dir is null or empty"); return PMT_ERROR_INVALID_ARGUMENT; }
        pmt_status_t st = PMT_OK;
        pmt::Result r = t->core.StartRecording(dir, &st);
        if (!r) { SetError(r.message.c_str()); return st; }
        return PMT_OK;
    });
}

PMTRACK_API pmt_status_t pmt_record_stop(pmt_tracker_t* t) {
    return Guard([&]() -> pmt_status_t {
        if (t == nullptr) { SetError("pmt_record_stop: null handle"); return PMT_ERROR_INVALID_HANDLE; }
        pmt_status_t st = PMT_OK;
        pmt::Result r = t->core.StopRecording(&st);
        if (!r) { SetError(r.message.c_str()); return st; }
        return PMT_OK;
    });
}

PMTRACK_API int64_t pmt_tracker_latest_seq(pmt_tracker_t* t) {
    if (t == nullptr) return 0;
    return t->core.snapshots().LatestSeq();
}

PMTRACK_API pmt_status_t pmt_tracker_get_objects(pmt_tracker_t* t, pmt_object_t* out, int32_t capacity,
                                                 int32_t* outCount, int64_t* outSeq) {
    return Guard([&]() -> pmt_status_t {
        if (t == nullptr) { SetError("pmt_tracker_get_objects: null handle"); return PMT_ERROR_INVALID_HANDLE; }
        if (outCount == nullptr) { SetError("pmt_tracker_get_objects: outCount is null"); return PMT_ERROR_INVALID_ARGUMENT; }
        if (capacity < 0) { SetError("pmt_tracker_get_objects: negative capacity"); return PMT_ERROR_INVALID_ARGUMENT; }
        if (capacity > 0 && out == nullptr) { SetError("pmt_tracker_get_objects: out is null"); return PMT_ERROR_INVALID_ARGUMENT; }
        int64_t seq = 0, ts = 0;
        t->core.snapshots().Read(out, capacity, outCount, &seq, &ts);
        if (outSeq != nullptr) *outSeq = seq;
        return PMT_OK;
    });
}

PMTRACK_API pmt_status_t pmt_tracker_get_outline(pmt_tracker_t* t, int32_t trackId, float* xy, int32_t capacity,
                                                 int32_t* outCount, int32_t* outVersion) {
    return Guard([&]() -> pmt_status_t {
        if (t == nullptr) { SetError("pmt_tracker_get_outline: null handle"); return PMT_ERROR_INVALID_HANDLE; }
        if (outCount == nullptr) { SetError("pmt_tracker_get_outline: outCount is null"); return PMT_ERROR_INVALID_ARGUMENT; }
        if (capacity < 0) { SetError("pmt_tracker_get_outline: negative capacity"); return PMT_ERROR_INVALID_ARGUMENT; }
        if (capacity > 0 && xy == nullptr) { SetError("pmt_tracker_get_outline: xy is null"); return PMT_ERROR_INVALID_ARGUMENT; }
        *outCount = 0;
        if (outVersion != nullptr) *outVersion = 0;
        std::vector<pmt::Vec2> pts;
        uint32_t ver = 0;
        if (!t->core.GetOutline(trackId, &pts, &ver))
            return PMT_OK;
        if (static_cast<int64_t>(pts.size()) > capacity) {
            *outCount = static_cast<int32_t>(pts.size());
            SetError("pmt_tracker_get_outline: capacity too small");
            return PMT_ERROR_INVALID_ARGUMENT;
        }
        for (size_t i = 0; i < pts.size(); ++i) {
            xy[2 * i] = static_cast<float>(pts[i].x);
            xy[2 * i + 1] = static_cast<float>(pts[i].y);
        }
        *outCount = static_cast<int32_t>(pts.size());
        if (outVersion != nullptr) *outVersion = static_cast<int32_t>(ver & 0x7fffffffu);
        return PMT_OK;
    });
}

namespace {
void FillStats(const pmt::StatsReport& r, pmt_stats_t* out) noexcept {
    std::memset(out, 0, sizeof *out);
    out->seq = r.seq;
    out->deviceTimestampUs = r.deviceTimestampUs;
    out->perceptionMs = r.perceptionP50Ms;
    out->latencyMs = r.latencyP50Ms;
    out->depthFps = r.depthFps;
    out->irFps = r.irFps;
    out->droppedFrames = r.droppedFrames;
    out->deviceState = r.deviceState;
}
} // namespace

PMTRACK_API pmt_status_t pmt_tracker_get_stats(pmt_tracker_t* t, pmt_stats_t* out) {
    return Guard([&]() -> pmt_status_t {
        if (t == nullptr) { SetError("pmt_tracker_get_stats: null handle"); return PMT_ERROR_INVALID_HANDLE; }
        if (out == nullptr) { SetError("pmt_tracker_get_stats: out is null"); return PMT_ERROR_INVALID_ARGUMENT; }
        FillStats(t->core.Stats(), out);
        return PMT_OK;
    });
}

PMTRACK_API pmt_status_t pmt_tracker_get_stats_ex(pmt_tracker_t* t, pmt_stats_ex_t* out) {
    return Guard([&]() -> pmt_status_t {
        if (t == nullptr) { SetError("pmt_tracker_get_stats_ex: null handle"); return PMT_ERROR_INVALID_HANDLE; }
        if (out == nullptr) { SetError("pmt_tracker_get_stats_ex: out is null"); return PMT_ERROR_INVALID_ARGUMENT; }
        const pmt::StatsReport r = t->core.Stats();
        std::memset(out, 0, sizeof *out);
        FillStats(r, &out->base);
        out->perceptionP50Ms = r.perceptionP50Ms;
        out->perceptionP95Ms = r.perceptionP95Ms;
        out->latencyP50Ms = r.latencyP50Ms;
        out->latencyP95Ms = r.latencyP95Ms;
        out->objectCount = r.objectCount;
        out->flags = r.calibFlags;
        return PMT_OK;
    });
}

PMTRACK_API pmt_status_t pmt_tracker_copy_debug_image(pmt_tracker_t* t, int32_t which, uint8_t* buf, size_t cap,
                                                      int32_t* w, int32_t* h) {
    return Guard([&]() -> pmt_status_t {
        if (t == nullptr) { SetError("pmt_tracker_copy_debug_image: null handle"); return PMT_ERROR_INVALID_HANDLE; }
        if (w == nullptr || h == nullptr) { SetError("pmt_tracker_copy_debug_image: w/h is null"); return PMT_ERROR_INVALID_ARGUMENT; }
        if (buf == nullptr && cap != 0) { SetError("pmt_tracker_copy_debug_image: buf is null"); return PMT_ERROR_INVALID_ARGUMENT; }
        *w = 0;
        *h = 0;
        std::string msg;
        const pmt_status_t st = t->core.CopyDebugImage(which, buf, cap, w, h, &msg);
        if (st != PMT_OK) SetError(("pmt_tracker_copy_debug_image: " + msg).c_str());
        return st;
    });
}

PMTRACK_API pmt_status_t pmt_tracker_reload_rig(pmt_tracker_t* t) {
    return Guard([&]() -> pmt_status_t {
        if (t == nullptr) { SetError("pmt_tracker_reload_rig: null handle"); return PMT_ERROR_INVALID_HANDLE; }
        pmt_status_t status = PMT_OK;
        const pmt::Result r = t->core.ReloadRig(&status);
        if (!r) {
            SetError(("pmt_tracker_reload_rig: " + r.message).c_str());
            return status;
        }
        return PMT_OK;
    });
}

PMTRACK_API pmt_status_t pmt_calib_health_check(pmt_tracker_t* t, float* outDriftMm) {
    return Guard([&]() -> pmt_status_t {
        if (t == nullptr) { SetError("pmt_calib_health_check: null handle"); return PMT_ERROR_INVALID_HANDLE; }
        if (outDriftMm == nullptr) { SetError("pmt_calib_health_check: outDriftMm is null"); return PMT_ERROR_INVALID_ARGUMENT; }
        *outDriftMm = -1.0f;
        pmt::TrackerCore::DriftReport rep;
        pmt_status_t status = PMT_OK;
        const pmt::Result r = t->core.HealthCheck(&rep, &status);
        if (!r) {
            SetError(("pmt_calib_health_check: " + r.message).c_str());
            return status;
        }
        *outDriftMm = rep.driftMm;
        return PMT_OK;
    });
}

namespace {
struct LogCallbackState {
    pmt_log_callback_t cb = nullptr;
    void* user = nullptr;
};
LogCallbackState g_logCb;

void LogAdapter(pmsdk::LogLevel level, std::string_view message, void* userData) {
    auto* st = static_cast<LogCallbackState*>(userData);
    if (st->cb == nullptr) return;
    const std::string copy(message);
    st->cb(static_cast<int32_t>(level), copy.c_str(), st->user);
}
} // namespace

PMTRACK_API pmt_status_t pmt_log_configure(const char* dir, int32_t level, int32_t keepDays) {
    return Guard([&]() -> pmt_status_t {
        if (level < 1 || level > 4) { SetError("pmt_log_configure: level must be 1..4"); return PMT_ERROR_INVALID_ARGUMENT; }
        pmt::log::SetLevel(static_cast<pmsdk::LogLevel>(level));
        if (dir == nullptr) {
            pmt::log::DisableFile();
            return PMT_OK;
        }
        const pmt::Result r = pmt::log::ConfigureFile(dir, keepDays <= 0 ? 7 : keepDays);
        if (!r) { SetError(("pmt_log_configure: " + r.message).c_str()); return PMT_ERROR_IO; }
        return PMT_OK;
    });
}

PMTRACK_API void pmt_log_set_callback(pmt_log_callback_t cb, void* userData) {
    if (cb == nullptr) {
        pmt::log::SetCallback(nullptr, nullptr);
        g_logCb = {};
        return;
    }
    g_logCb = {cb, userData};
    pmt::log::SetCallback(&LogAdapter, &g_logCb);
}

} // extern "C"
