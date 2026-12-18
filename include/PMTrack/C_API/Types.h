/**
 * @file Types.h
 * @brief Flat C types for the PMTrackSDK C-API — the only stable ABI (mirrors PMSDK D-006).
 *
 * No C++ types, STL, or exceptions cross this boundary. Structs are plain POD with fixed-width
 * members so C#/P-Invoke can blit them directly (layout is pinned by pmtrack/tests/LayoutTests.cpp).
 * Enumerations are 32-bit ints.
 */
#pragma once

#include "PMTrack/Core/Export.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Status codes returned by C-API functions. */
typedef enum {
    PMT_OK = 0,                     /**< Operation succeeded. */
    PMT_ERROR_INVALID_ARGUMENT = 1, /**< A null or out-of-range argument was supplied. */
    PMT_ERROR_INVALID_HANDLE = 2,   /**< The tracker handle was null/invalid. */
    PMT_ERROR_DEVICE = 3,           /**< Camera/device failure (or feature not available). */
    PMT_ERROR_CALIBRATION = 4,      /**< Rig profile missing, invalid or stale. */
    PMT_ERROR_IO = 5,               /**< File or network I/O failure. */
    PMT_ERROR_UNKNOWN = 6           /**< An unexpected internal error occurred. */
} pmt_status_t;

/** @brief Class of a tracked tabletop object. */
typedef enum {
    PMT_CLASS_CARD = 0,
    PMT_CLASS_BOOK = 1,
    PMT_CLASS_MOLD = 2
} pmt_class_t;

/** @brief Lifecycle state of a tracked object. */
typedef enum {
    PMT_STATE_APPEARING = 0,
    PMT_STATE_MOVING = 1,
    PMT_STATE_SETTLING = 2,
    PMT_STATE_PLACED = 3,
    PMT_STATE_OCCLUDED = 4,
    PMT_STATE_LIFTED = 5,
    PMT_STATE_REMOVED = 6
} pmt_state_t;

/** @brief Opaque tracker handle. */
typedef struct pmt_tracker_t pmt_tracker_t;

/** Capacity (including the terminating NUL) of each path field in @ref pmt_config_t. */
#define PMT_MAX_PATH 260
/** Capacity (including the terminating NUL) of the OSC host field in @ref pmt_config_t. */
#define PMT_MAX_HOST 64
/** Capacity (including the terminating NUL) of @ref pmt_object_t::typeId. */
#define PMT_MAX_TYPE_ID 32

/**
 * @brief One tracked object in table coordinates (millimetres, table frame; see plan section 2).
 *
 * Layout (size 88, alignment 8): trackId@0, typeId@4, instanceId@36, team@40, cls@44, state@48,
 * x_mm@52 ... confidence@72, 4 bytes implicit padding@76, deviceTimestampUs@80.
 */
typedef struct {
    int32_t trackId;                    /**< Stable per-track id. */
    char typeId[PMT_MAX_TYPE_ID];       /**< Catalogue type id, UTF-8, NUL-terminated. */
    int32_t instanceId;                 /**< Catalogue instance id (-1 if unknown). */
    int32_t team;                       /**< Team index (-1 if none). */
    pmt_class_t cls;                    /**< @ref pmt_class_t (32-bit). */
    pmt_state_t state;                  /**< @ref pmt_state_t (32-bit). */
    float x_mm, y_mm;                   /**< Position on the table (mm). */
    float theta_deg;                    /**< Orientation (degrees). */
    float vx_mm_s, vy_mm_s;             /**< Velocity (mm/s). */
    float confidence;                   /**< [0,1]. */
    int64_t deviceTimestampUs;          /**< Device timestamp (microseconds); 8-byte aligned. */
} pmt_object_t;

/**
 * @brief Tracker statistics.
 *
 * Layout (size 40, alignment 8): seq@0, deviceTimestampUs@8, perceptionMs@16, latencyMs@20,
 * depthFps@24, irFps@28, droppedFrames@32, deviceState@36. No padding.
 * deviceState: 0 = stopped/not started, 1 = running, 2 = replay ended (source exhausted),
 * 3 = device lost / source failure.
 */
typedef struct {
    int64_t seq;                        /**< Snapshot sequence number. */
    int64_t deviceTimestampUs;          /**< Timestamp of the latest frame (us). */
    float perceptionMs;                 /**< Perception time per frame (ms). */
    float latencyMs;                    /**< Device-to-snapshot latency (ms). */
    float depthFps, irFps;              /**< Measured stream rates. */
    int32_t droppedFrames;              /**< Frames dropped by the ring buffer. */
    int32_t deviceState;                /**< Device state code (0 = not started). */
} pmt_stats_t;

/** @brief Selector for @ref pmt_tracker_copy_debug_image. All images are 8-bit grayscale, row-major. */
typedef enum {
    PMT_IMAGE_DEPTH = 0,  /**< Depth, normalised to 0..255 (near = dark). */
    PMT_IMAGE_IR = 1,     /**< Infrared (mono) image. */
    PMT_IMAGE_COLOUR = 2, /**< Colour/diagnostic view (not available from the synthetic source). */
    PMT_IMAGE_HEIGHT = 3  /**< Height above the table plane, 4 grey levels per mm (saturates at 63 mm). */
} pmt_image_t;

/**
 * @brief Extended statistics (percentiles over a sliding window of the last 256 frames).
 *
 * Layout (size 64, alignment 8): base@0 (pmt_stats_t, 40 bytes), perceptionP50Ms@40, perceptionP95Ms@44,
 * latencyP50Ms@48, latencyP95Ms@52, objectCount@56, flags/reserved@60 (anonymous union, same 4 bytes).
 * base.perceptionMs and base.latencyMs are the p50 values.
 */
typedef struct {
    pmt_stats_t base;          /**< Same content as @ref pmt_tracker_get_stats. */
    float perceptionP50Ms;     /**< Perception time per frame, median (ms). */
    float perceptionP95Ms;     /**< Perception time per frame, 95th percentile (ms). */
    float latencyP50Ms;        /**< Device timestamp to snapshot, median (ms). */
    float latencyP95Ms;        /**< Device timestamp to snapshot, 95th percentile (ms). */
    int32_t objectCount;       /**< Objects in the latest snapshot. */
    union {
        int32_t flags;         /**< Bit field of PMT_STATS_FLAG_* (0 = all healthy / unknown). */
        int32_t reserved;      /**< Original (v1) name of the same 4 bytes; offset and size unchanged. */
    };
} pmt_stats_ex_t;

/** @brief pmt_stats_ex_t::flags bit 0: the C6 health check measured corner-marker drift above PMT_CALIB_DRIFT_THRESHOLD_MM. */
#define PMT_STATS_FLAG_CALIB_DRIFT 1
/** @brief Less than 60 % of the play-area cells have depth data (sunlight / IR flooding). Additive (M7-03). */
#define PMT_STATS_FLAG_LOW_DEPTH 2
/** @brief Perception p95 above its budget; glyph detection runs on every second frame. Additive (M7-03). */
#define PMT_STATS_FLAG_OVERLOAD 4
/** @brief Corner-marker drift (mm) above which the rig counts as bumped and recalibration is advised (plan 3.4, C6). */
#define PMT_CALIB_DRIFT_THRESHOLD_MM 2.0f

/** @brief Log callback: level is a PMSDK LogLevel value (1 debug, 2 info, 3 warn, 4 error). */
typedef void (*pmt_log_callback_t)(int32_t level, const char* message, void* userData);

/**
 * @brief Tracker configuration. All strings are UTF-8, NUL-terminated inside their fixed arrays
 *        (maximum length is capacity minus one); an empty string means "not set".
 *
 * Layout (size 848, alignment 4): rigProfilePath@0, cataloguePath@260, replayPath@520,
 * oscOutHost@780, oscOutPort@844.
 */
typedef struct {
    char rigProfilePath[PMT_MAX_PATH];  /**< Rig profile exported by the SDK calibration. */
    char cataloguePath[PMT_MAX_PATH];   /**< Object catalogue directory (content/objects). */
    char replayPath[PMT_MAX_PATH];      /**< Recorded session to replay; empty = live device. */
    char oscOutHost[PMT_MAX_HOST];      /**< OSC output host; empty disables OSC output. */
    int32_t oscOutPort;                 /**< OSC output UDP port, 1..65535 (0 only if host empty). */
} pmt_config_t;

#ifdef __cplusplus
}
#endif
