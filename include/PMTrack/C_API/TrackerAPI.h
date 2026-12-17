/**
 * @file TrackerAPI.h
 * @brief PMTrackSDK C-API — tabletop object tracker (OAK camera to tracked objects).
 *
 * SKELETON STATUS: only version, error reporting, configuration and handle lifetime are
 * functional. start/stop report PMT_ERROR_DEVICE; get_objects/get_stats return empty data.
 *
 * All functions validate their arguments and never throw across the boundary; failures return a
 * non-zero @ref pmt_status_t (or null) and set a per-thread message retrievable via
 * @ref pmt_get_last_error.
 */
#pragma once

#include "PMTrack/C_API/Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Module version (semantic). Any pointer may be null. */
PMTRACK_API void pmt_get_version(int* major, int* minor, int* patch);

/** @brief Message for the most recent failing call on this thread (never null; may be empty). */
PMTRACK_API const char* pmt_get_last_error(void);

/** @brief Fill @p cfg with defaults (empty paths, OSC 127.0.0.1:9100). Null is ignored. */
PMTRACK_API void pmt_config_default(pmt_config_t* cfg);

/**
 * @brief Create a tracker. The configuration is copied and validated.
 * @param cfg Configuration (must not be null; strings must be NUL-terminated within their arrays;
 *            oscOutPort must be in 0..65535, and non-zero when oscOutHost is non-empty).
 * @return Handle, or null on failure (see @ref pmt_get_last_error).
 */
PMTRACK_API pmt_tracker_t* pmt_tracker_create(const pmt_config_t* cfg);

/** @brief Destroy a tracker. Null is ignored. */
PMTRACK_API void pmt_tracker_destroy(pmt_tracker_t* t);

/** @brief Start the live device or replay. Skeleton: always PMT_ERROR_DEVICE (null handle: INVALID_HANDLE). */
PMTRACK_API pmt_status_t pmt_tracker_start(pmt_tracker_t* t);

/** @brief Stop the tracker. Skeleton: always PMT_ERROR_DEVICE (null handle: INVALID_HANDLE). */
PMTRACK_API pmt_status_t pmt_tracker_stop(pmt_tracker_t* t);

/** @brief Sequence number of the latest snapshot (0 = none yet, or null handle). */
PMTRACK_API int64_t pmt_tracker_latest_seq(pmt_tracker_t* t);

/**
 * @brief Copy the latest snapshot's objects.
 * @param out Caller array of @p capacity objects (may be null only when capacity is 0).
 * @param capacity Number of elements in @p out (must be >= 0).
 * @param outCount Receives the number of objects written (<= capacity). Required.
 * @param outSeq Receives the snapshot sequence number. Optional (may be null).
 */
PMTRACK_API pmt_status_t pmt_tracker_get_objects(pmt_tracker_t* t, pmt_object_t* out, int32_t capacity,
                                                 int32_t* outCount, int64_t* outSeq);

/** @brief Copy the current statistics into @p out (required). */
PMTRACK_API pmt_status_t pmt_tracker_get_stats(pmt_tracker_t* t, pmt_stats_t* out);

#ifdef __cplusplus
}
#endif
