# PMTrackSDK

Tabletop perception for PMArtGen: an OAK camera (or a recorded session) in, tracked objects out
(cards by ArUco glyph, books by depth, with ids, poses, velocities and a lifecycle state).
Independent product from PMSDK (decision D-060). Contract: `PMArtGen/docs/06_Interfaces_v1.md`
(frozen v1: additions only).

Two ways to use it:

1. **In process**: link `PMTrackSDK.dll` and call the C API below (`include/PMTrack/C_API/TrackerAPI.h`).
2. **Out of process**: run `PMTrackService.exe` (see `service/` and the end of this file); any engine
   receives OSC v1 over UDP.

## API overview

Header `PMTrack/C_API/TrackerAPI.h` (functions) and `PMTrack/C_API/Types.h` (POD types). Everything is
`extern "C"`, no C++ types cross the boundary. Units: millimetres in the table frame, degrees counter-clockwise.

| Area | Functions |
|---|---|
| Meta | `pmt_get_version`, `pmt_get_last_error` |
| Lifetime | `pmt_config_default`, `pmt_tracker_create`, `pmt_tracker_destroy`, `pmt_tracker_start`, `pmt_tracker_stop` |
| Results | `pmt_tracker_latest_seq`, `pmt_tracker_get_objects`, `pmt_tracker_get_stats`, `pmt_tracker_get_stats_ex`, `pmt_tracker_copy_debug_image` |
| Calibration | `pmt_tracker_reload_rig`, `pmt_calib_health_check` |
| Recording | `pmt_record_start`, `pmt_record_stop` |
| Logging | `pmt_log_configure`, `pmt_log_set_callback` |

Sources (`pmt_config_t::replayPath`): a session folder (optionally `"<dir>?fast,speed=2,loop"`),
`"synthetic:"` (deterministic test source) or empty for the live OAK (not implemented yet, M2-01:
`pmt_tracker_start` returns `PMT_ERROR_DEVICE`).

There are no events: poll `pmt_tracker_latest_seq` / `pmt_tracker_get_objects` and diff snapshots per
`trackId`; a lost sample never loses an event.

### Device state

`pmt_stats_t::deviceState` (and `/pm/v1/stats`): 0 = stopped/not started, 1 = running, 2 = replay ended
(source exhausted), 3 = device lost / source failure (the live watchdog arrives with M2-01).

### Health check (C6)

`pmt_calib_health_check(t, &driftMm)` compares the corner markers (ids 46..49) seen by the card channel
with `table.cornerMarkersMm` of the rig profile. Drift above `PMT_CALIB_DRIFT_THRESHOLD_MM` (2 mm) sets
`PMT_STATS_FLAG_CALIB_DRIFT` in `pmt_stats_ex_t::flags` (also re-evaluated automatically about once a second) and logs a warning.

## Error handling

Every function returns a `pmt_status_t` (or null for `pmt_tracker_create`). On failure a human-readable,
thread-local message is available from `pmt_get_last_error()` (never null; valid until the next failing call
on that thread). Errors name the file and field for profile problems. No exception crosses the boundary;
unexpected exceptions become `PMT_ERROR_UNKNOWN`.

| Status | Typical cause |
|---|---|
| `PMT_ERROR_INVALID_ARGUMENT` | null/negative argument, buffer too small (`w`/`h` are still filled), unknown selector |
| `PMT_ERROR_INVALID_HANDLE` | null handle |
| `PMT_ERROR_DEVICE` | live device not available, recording on a stopped tracker, no corner marker seen yet |
| `PMT_ERROR_CALIBRATION` | rig profile missing/invalid (the previous profile stays active on a failed reload) |
| `PMT_ERROR_IO` | session or folder cannot be read/created |

## Thread-safety

- Any function may be called from any thread on the same handle.
- `start`/`stop`/`reload_rig`/`record_*` are serialised internally. Readers (`get_objects`, `get_stats*`,
  `copy_debug_image`, `latest_seq`, `calib_health_check`) take short locks, only to copy.
- Perception runs on internal threads; the call that you make never does perception work.
- Do not call anything on a handle while another thread destroys it.
- Logging and the log callback are process-wide; the callback runs on the logging thread.

## Minimal C example

```c
#include <stdio.h>
#include "PMTrack/C_API/TrackerAPI.h"

int main(void) {
    pmt_config_t cfg;
    pmt_config_default(&cfg);
    snprintf(cfg.rigProfilePath, sizeof cfg.rigProfilePath, "%s", "config/rigs/my-rig/rig_calibration.json");
    snprintf(cfg.cataloguePath,  sizeof cfg.cataloguePath,  "%s", "content/objects");
    snprintf(cfg.replayPath,     sizeof cfg.replayPath,     "%s", "sessions/demo");   // or "synthetic:"

    pmt_tracker_t* t = pmt_tracker_create(&cfg);
    if (!t) { fprintf(stderr, "create: %s\n", pmt_get_last_error()); return 1; }
    if (pmt_tracker_start(t) != PMT_OK) {
        fprintf(stderr, "start: %s\n", pmt_get_last_error());
        pmt_tracker_destroy(t);
        return 1;
    }

    int64_t lastSeq = 0;
    for (int i = 0; i < 300; ++i) {                       /* ~5 s at 60 polls/s */
        int64_t seq = pmt_tracker_latest_seq(t);
        if (seq != lastSeq) {
            pmt_object_t objs[32];
            int32_t n = 0;
            if (pmt_tracker_get_objects(t, objs, 32, &n, &lastSeq) == PMT_OK)
                for (int k = 0; k < n; ++k)
                    printf("#%d %s state=%d at (%.1f, %.1f) mm, %.1f deg\n", objs[k].trackId, objs[k].typeId,
                           (int)objs[k].state, objs[k].x_mm, objs[k].y_mm, objs[k].theta_deg);
        }
        /* sleep ~16 ms */
    }

    float drift = 0;
    if (pmt_calib_health_check(t, &drift) == PMT_OK && drift > PMT_CALIB_DRIFT_THRESHOLD_MM)
        printf("rig moved by %.1f mm: recalibrate\n", drift);

    pmt_tracker_stop(t);
    pmt_tracker_destroy(t);
    return 0;
}
```

## Layout stability

`pmt_object_t` (88 B), `pmt_stats_t` (40 B), `pmt_stats_ex_t` (64 B) and `pmt_config_t` (848 B) are pinned by
`pmtrack/tests/LayoutTests.cpp` for C# `[StructLayout]` marshalling. The last 4 bytes of `pmt_stats_ex_t` are
an anonymous union of `reserved` (v1 name) and `flags` (same offset and size).
