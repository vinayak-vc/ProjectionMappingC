/**
 * @file OakPluginAbi.h
 * @brief Plain-C ABI between PMTrack (static CRT) and the DepthAI plugin PMTrackOak (dynamic CRT).
 *
 * Why a plugin: prebuilt depthai-core passes std::string/std::vector across its DLL boundary, so it
 * must share the dynamic CRT, while PMTrack builds with the static one (same reason as PMSDKOakCamera,
 * D-044). All DepthAI code lives in the plugin (D-018: a v3 port touches only that file). The core
 * loads it at runtime, so PMTrack builds and tests with no DepthAI installed.
 *
 * Calls on one handle come from one thread (the capture thread). Every function is exception-safe:
 * nothing throws across this boundary. Strings are UTF-8, NUL-terminated.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief ABI version the plugin implements; the host refuses a different value. */
#define PMT_OAK_ABI_VERSION 1

/** @brief Device settings (all fields are applied at open). */
typedef struct pmt_oak_open_t {
    int32_t structSize;   /**< sizeof(pmt_oak_open_t), for forward checks. */
    int32_t fps;          /**< Stereo/mono frame rate (default 30). */
    int32_t exposureUs;   /**< Fixed mono exposure in microseconds; 0 = auto. */
    int32_t iso;          /**< Fixed ISO when exposureUs > 0 (default 400). */
    float dotIntensity;    /**< IR dot projector intensity 0..1 (0 = off). */
    float floodIntensity;  /**< IR flood light intensity 0..1 (0 = off). */
    int32_t mainsHz;      /**< Anti-banding mains frequency: 50, 60 or 0 = off. */
    int32_t median;       /**< Depth median filter kernel: 0 = off, 3, 5 or 7. */
    int32_t lrCheck;      /**< Left-right consistency check: 1 = on, 0 = off (faster, more outliers). */
    int32_t postFilters;  /**< Device depth post-filters (spatial, temporal, speckle, decimation): 1 = on, 0 = off. */
} pmt_oak_open_t;

/** @brief Result codes of pmt_oak_read. */
enum { PMT_OAK_FRAME = 1, PMT_OAK_TIMEOUT = 0, PMT_OAK_LOST = -1 };

/**
 * @brief Function table; the host fills it from the plugin's exports or, in tests, from a fake.
 * The names of the exported symbols are the member names prefixed with "pmt_oak_".
 */
typedef struct pmt_oak_api_t {
    /** @return PMT_OAK_ABI_VERSION. */
    int32_t (*abi_version)(void);
    /** @brief Open the device and start streaming; @p w/@p h receive the frame size.
     *  @return 0 on success; otherwise a message is written to @p err (capacity @p errCap). */
    int32_t (*open)(const pmt_oak_open_t* cfg, void** handle, int32_t* w, int32_t* h, char* err,
                    int32_t errCap);
    /** @brief Wait up to @p timeoutMs for the next frame.
     *  @p depth (w*h uint16, mm, 0 = invalid) and @p ir (w*h uint8) are written; @p hasIr says whether
     *  ir was filled. @p devTsUs is the device clock, @p hostTsUs the same instant on the host steady
     *  clock; @p seq the device sequence number (gaps = frames lost on the device/USB). */
    int32_t (*read)(void* handle, uint16_t* depth, uint8_t* ir, int32_t* hasIr, int64_t* devTsUs,
                    int64_t* hostTsUs, int64_t* seq, int32_t timeoutMs);
    /** @brief Last error text of @p handle (valid until the next call on it). */
    const char* (*last_error)(void* handle);
    /** @brief Stop streaming and release the device. Idempotent per handle; frees the handle. */
    void (*close)(void* handle);
} pmt_oak_api_t;

#ifdef __cplusplus
} // extern "C"
#endif
