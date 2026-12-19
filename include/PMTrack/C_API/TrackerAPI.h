/**
 * @file TrackerAPI.h
 * @brief PMTrackSDK C-API — tabletop object tracker (OAK camera to tracked objects).
 *
 * STATUS (API v1 complete, M2-10): every function of docs/06_Interfaces_v1.md section 2 exists and works:
 * version, error reporting, configuration, handle lifetime, rig profile + catalogue loading, the
 * synthetic frame source ("synthetic:" replayPath), session replay (any other @c replayPath is a session
 * folder), perception (cards + books -> tracked objects), snapshots, stats (+ extended), debug images,
 * session recording, rig reload, the C6 health check and logging. The live OAK device (M2-01) is selected by
 * an empty @c replayPath (or "oak:fps=30,..."); it needs the PMTrackOak plugin and a camera, else
 * pmt_tracker_start fails with PMT_ERROR_DEVICE.
 *
 * Conventions
 *  - All functions validate their arguments and never throw across the boundary; failures return a
 *    non-zero @ref pmt_status_t (or null) and set a per-thread message retrievable via
 *    @ref pmt_get_last_error (valid until the next failing call on the same thread).
 *  - Thread-safety: functions may be called from any thread on the same handle. Lifecycle calls
 *    (start/stop/reload_rig/record_*) are serialised internally; readers (objects, stats, images, seq,
 *    health check) never block the perception thread for more than a copy. Do not call any function on a
 *    handle concurrently with pmt_tracker_destroy.
 *  - Units: millimetres, table frame, degrees counter-clockwise seen from above (docs/06 section 1).
 *  - Strings are UTF-8 in fixed arrays, always NUL-terminated.
 *  - Additions only: layouts of the POD structs are frozen (pinned by pmtrack/tests/LayoutTests.cpp).
 */
#pragma once

#include "PMTrack/C_API/Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Module version (semantic, independent of the PMSDK version).
 * @param major,minor,patch Receive the version components; any of them may be null.
 */
PMTRACK_API void pmt_get_version(int* major, int* minor, int* patch);

/**
 * @brief Message for the most recent failing call on this thread.
 * @return Never null (empty if nothing failed yet). The pointer stays valid until the next failing
 *         call on the same thread; copy it if you need it longer.
 */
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

/** @brief Destroy a tracker: stops it first (joins the threads, finishes a recording). Null is ignored. */
PMTRACK_API void pmt_tracker_destroy(pmt_tracker_t* t);

/**
 * @brief Start capture and perception. @c replayPath "synthetic:" (optionally "synthetic:fps=60,w=64,h=48")
 *        selects the deterministic synthetic source. Any other path is a recorded session folder
 *        (optionally "<dir>?fast,speed=2,loop"): see ReplayFrameSource. Fast replay is lossless and
 *        deterministic; stats deviceState becomes 2 when a replay has ended and all frames are
 *        processed. The live device (empty path, or "oak:<options>", see OakFrameSource.h) loads the
 *        PMTrackOak plugin; failure to load or open returns PMT_ERROR_DEVICE ("live device: ..."), a
 *        bad option PMT_ERROR_INVALID_ARGUMENT. While the camera is lost and being reconnected,
 *        deviceState is 3 and becomes 1 again when frames resume. An unreadable session returns PMT_ERROR_IO.
 *        Starting a running tracker is a no-op (PMT_OK). A tracker can be stopped and started again.
 */
PMTRACK_API pmt_status_t pmt_tracker_start(pmt_tracker_t* t);

/**
 * @brief Stop capture and perception (joins threads), finish a running recording and publish an empty snapshot.
 *        Idempotent. Used by the service for the OSC command @c release_device (frees the camera).
 * @return PMT_OK, or PMT_ERROR_INVALID_HANDLE.
 */
PMTRACK_API pmt_status_t pmt_tracker_stop(pmt_tracker_t* t);

/**
 * @brief Sequence number of the latest snapshot: cheap change detector for pollers (read the objects
 *        only when it moved). Monotonic across stop/start of the same handle.
 * @return 0 if no snapshot was published yet or the handle is null.
 */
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

/** @brief Most points of an object outline (pmt_tracker_get_outline). */
#define PMT_MAX_OUTLINE_POINTS 64

/**
 * @brief Copy the exact outline of an object of the latest snapshot (additive, SKIN-01). Objects found by the
 *        camera-image (silhouette) channel have one; cards and depth-only objects do not.
 * @param trackId Track id from pmt_tracker_get_objects.
 * @param xy Caller array of 2 * @p capacity floats: x0, y0, x1, y1, ... in mm, in the LOCAL frame of the object's
 *        reported pose (origin x_mm/y_mm, +X along theta_deg), counter-clockwise seen from above.
 * @param capacity Points that fit in @p xy (PMT_MAX_OUTLINE_POINTS always suffices); must be >= 0.
 * @param outCount Receives the number of points written; 0 when the object has no outline. Required.
 * @param outVersion Receives a number that changes whenever the outline changes (0 when none). Optional.
 * @return PMT_OK (also when there is no outline: outCount 0), PMT_ERROR_INVALID_ARGUMENT when @p capacity is too
 *         small for the outline (outCount then holds the needed count).
 */
PMTRACK_API pmt_status_t pmt_tracker_get_outline(pmt_tracker_t* t, int32_t trackId, float* xy, int32_t capacity,
                                                 int32_t* outCount, int32_t* outVersion);

/**
 * @brief Copy the current statistics (fps, perception time and latency medians, drops, device state).
 * @param out Destination (required). Thread-safe. deviceState: 0 stopped/not started, 1 running, 2 replay ended (source exhausted), 3 device lost / source failure.
 */
PMTRACK_API pmt_status_t pmt_tracker_get_stats(pmt_tracker_t* t, pmt_stats_t* out);

/**
 * @brief Extended statistics (percentiles over the last 256 frames, object count, health flags).
 * @param out Destination (required). @c out->flags carries @ref PMT_STATS_FLAG_CALIB_DRIFT once the C6
 *            health check measured drift above @ref PMT_CALIB_DRIFT_THRESHOLD_MM. Thread-safe.
 */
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
