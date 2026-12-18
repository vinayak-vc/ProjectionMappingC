/**
 * @file TrackerAPI.h
 * @brief PMTrackSDK C-API — tabletop object tracker (OAK camera to tracked objects).
 *
 * STATUS: version, error reporting, configuration, handle lifetime, rig profile + catalogue loading,
 * the synthetic frame source ("synthetic:" replayPath), perception thread, snapshots, stats, debug
 * images, logging, session replay (any other @c replayPath is a session folder) and session
 * recording are functional. The live OAK device (M2-01) is not yet implemented.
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

/**
 * @brief Start capture and perception. @c replayPath "synthetic:" (optionally "synthetic:fps=60,w=64,h=48")
 *        selects the deterministic synthetic source. Any other path is a recorded session folder
 *        (optionally "<dir>?fast,speed=2,loop"): see ReplayFrameSource. Fast replay is lossless and
 *        deterministic; stats deviceState becomes 2 when a replay has ended and all frames are
 *        processed. The live device (empty path) returns PMT_ERROR_DEVICE ("live device not
 *        implemented (M2-01)"); an unreadable session returns PMT_ERROR_IO.
 *        Starting a running tracker is a no-op (PMT_OK). A tracker can be stopped and started again.
 */
PMTRACK_API pmt_status_t pmt_tracker_start(pmt_tracker_t* t);

/** @brief Stop capture and perception (joins threads) and publish an empty snapshot. Idempotent. */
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

/** @brief Copy the current statistics into @p out (required). Thread-safe. */
PMTRACK_API pmt_status_t pmt_tracker_get_stats(pmt_tracker_t* t, pmt_stats_t* out);

/** @brief Extended statistics (percentiles, object count) into @p out (required). Thread-safe. */
PMTRACK_API pmt_status_t pmt_tracker_get_stats_ex(pmt_tracker_t* t, pmt_stats_ex_t* out);

/**
 * @brief Copy the latest debug image (8-bit grayscale, row-major, width*height bytes).
 * @param which A @ref pmt_image_t value.
 * @param buf Destination; may be null only when @p cap is 0 (size query).
 * @param cap Capacity of @p buf in bytes.
 * @param w,h Receive the image size (required; 0 x 0 if no frame has been processed yet, in which
 *            case nothing is written and PMT_OK is returned).
 * @return PMT_ERROR_INVALID_ARGUMENT if @p cap is smaller than width*height (w/h are still set, so the
 *         caller can resize), or @p which is unknown; PMT_ERROR_DEVICE if the image is not available.
 */
PMTRACK_API pmt_status_t pmt_tracker_copy_debug_image(pmt_tracker_t* t, int32_t which, uint8_t* buf, size_t cap,
                                                      int32_t* w, int32_t* h);

/**
 * @brief Start recording the frames processed by a started tracker into a new session folder
 *        (format v1, streams "mono" and "depth", zlib; replayable via @c replayPath and readable
 *        by the lab tools). The folder must not already contain a session. Frames are copied and
 *        compressed on a worker thread; if it falls behind frames are dropped from the recording
 *        (never from tracking).
 * @return PMT_ERROR_DEVICE if the tracker is not started, PMT_ERROR_INVALID_ARGUMENT if a recording
 *         is already active or @p dir is null/empty, PMT_ERROR_IO if the folder cannot be created.
 */
PMTRACK_API pmt_status_t pmt_record_start(pmt_tracker_t* t, const char* dir);

/** @brief Finish the recording and finalise index.json. PMT_OK if none was active. */
PMTRACK_API pmt_status_t pmt_record_stop(pmt_tracker_t* t);

/**
 * @brief Reload the rig profile from the configured rigProfilePath (after recalibration). On failure the
 *        previous profile stays active and PMT_ERROR_CALIBRATION is returned with a message naming the
 *        file and field. PMT_ERROR_CALIBRATION if no profile is configured.
 */
PMTRACK_API pmt_status_t pmt_tracker_reload_rig(pmt_tracker_t* t);

/**
 * @brief C6 health check: compare the corner markers (ArUco ids 46..49) detected by the card channel with
 *        the expected positions in the rig profile (@c table.cornerMarkersMm, entry i = id 46+i).
 *
 * The drift is the largest distance (mm) between a marker's detected centre (mean of its last few
 * sightings since the tracker started, none older than 30 s) and its expected position. Needs a started
 * tracker that has seen at least one corner marker. A drift above @ref PMT_CALIB_DRIFT_THRESHOLD_MM also
 * sets @ref PMT_STATS_FLAG_CALIB_DRIFT in @ref pmt_stats_ex_t::flags (kept up to date automatically
 * about once a second as well) and logs a warning.
 *
 * @param outDriftMm Receives the drift in mm (required); -1 when it could not be measured.
 * @return PMT_OK (compare @p outDriftMm with the threshold), PMT_ERROR_CALIBRATION if there is no rig
 *         profile or it has no @c cornerMarkersMm, PMT_ERROR_DEVICE if no corner marker has been seen yet.
 */
PMTRACK_API pmt_status_t pmt_calib_health_check(pmt_tracker_t* t, float* outDriftMm);

/**
 * @brief Configure process-wide logging (opt-in: nothing is written until this or a callback is set).
 * @param dir Log directory for the rotating file sink (pmtrack-YYYYMMDD.log); empty means "logs";
 *            null disables the file sink (the level still applies to callbacks).
 * @param level Minimum level: 1 debug, 2 info, 3 warn, 4 error.
 * @param keepDays Days of log files to keep (<= 0 means the default, 7).
 */
PMTRACK_API pmt_status_t pmt_log_configure(const char* dir, int32_t level, int32_t keepDays);

/** @brief Install (or clear with null) a process-wide log callback; invoked on the logging thread. */
PMTRACK_API void pmt_log_set_callback(pmt_log_callback_t cb, void* userData);

#ifdef __cplusplus
}
#endif
