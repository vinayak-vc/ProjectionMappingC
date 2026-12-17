/**
 * @file TrackerAPI.cpp
 * @brief Skeleton implementation of the PMTrackSDK C-API. Contains all exceptions at the
 *        boundary (D-006); only the standard library is used.
 */
#include "PMTrack/C_API/TrackerAPI.h"

#include <cstring>
#include <new>
#include <string>

#include "PMTrack/Core/Version.h"

struct pmt_tracker_t {
    pmt_config_t config;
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
        pmt_tracker_t* t = new pmt_tracker_t;
        t->config = *cfg;
        return t;
    } catch (...) {
        SetError("pmt_tracker_create: allocation failed");
        return nullptr;
    }
}

PMTRACK_API void pmt_tracker_destroy(pmt_tracker_t* t) { delete t; }

PMTRACK_API pmt_status_t pmt_tracker_start(pmt_tracker_t* t) {
    return Guard([&]() -> pmt_status_t {
        if (t == nullptr) { SetError("pmt_tracker_start: null handle"); return PMT_ERROR_INVALID_HANDLE; }
        SetError("pmt_tracker_start: not implemented in skeleton");
        return PMT_ERROR_DEVICE;
    });
}

PMTRACK_API pmt_status_t pmt_tracker_stop(pmt_tracker_t* t) {
    return Guard([&]() -> pmt_status_t {
        if (t == nullptr) { SetError("pmt_tracker_stop: null handle"); return PMT_ERROR_INVALID_HANDLE; }
        SetError("pmt_tracker_stop: not implemented in skeleton");
        return PMT_ERROR_DEVICE;
    });
}

PMTRACK_API int64_t pmt_tracker_latest_seq(pmt_tracker_t* t) {
    (void)t;
    return 0;
}

PMTRACK_API pmt_status_t pmt_tracker_get_objects(pmt_tracker_t* t, pmt_object_t* out, int32_t capacity,
                                                 int32_t* outCount, int64_t* outSeq) {
    return Guard([&]() -> pmt_status_t {
        if (t == nullptr) { SetError("pmt_tracker_get_objects: null handle"); return PMT_ERROR_INVALID_HANDLE; }
        if (outCount == nullptr) { SetError("pmt_tracker_get_objects: outCount is null"); return PMT_ERROR_INVALID_ARGUMENT; }
        if (capacity < 0) { SetError("pmt_tracker_get_objects: negative capacity"); return PMT_ERROR_INVALID_ARGUMENT; }
        if (capacity > 0 && out == nullptr) { SetError("pmt_tracker_get_objects: out is null"); return PMT_ERROR_INVALID_ARGUMENT; }
        *outCount = 0;
        if (outSeq != nullptr) *outSeq = 0;
        return PMT_OK;
    });
}

PMTRACK_API pmt_status_t pmt_tracker_get_stats(pmt_tracker_t* t, pmt_stats_t* out) {
    return Guard([&]() -> pmt_status_t {
        if (t == nullptr) { SetError("pmt_tracker_get_stats: null handle"); return PMT_ERROR_INVALID_HANDLE; }
        if (out == nullptr) { SetError("pmt_tracker_get_stats: out is null"); return PMT_ERROR_INVALID_ARGUMENT; }
        std::memset(out, 0, sizeof *out);
        return PMT_OK;
    });
}

} // extern "C"
