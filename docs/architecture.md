# Architecture — ProjectionMappingSDK

## Layering (dependencies point downward only)

```
            +---------------------------+
            |          CAPI             |  stable C ABI, opaque handles
            +---------------------------+
            |       Serialization       |  project files (JSON/binary)
            +---------------------------+
            | Projection | Warp | Blend | Calibration | SkinGen
            +---------------------------+
            |         Geometry          |  mesh, spatial structures, curves
            +---------------------------+
            |           Math            |  vectors, matrices, transforms
            +---------------------------+
            |           Core            |  errors, logging, version, config
            +---------------------------+
   Utilities (cross-cutting; depends only on Core)
```

Rules:

- Core never depends on higher modules. No circular dependencies, ever.
- Feature modules (Projection/Warp/Blend/Calibration) may use Geometry, Math, Core,
  Utilities — never each other (coordination happens above, in Serialization/CAPI layer
  or the host app).
- OpenCV is confined to Calibration and SkinGen (photo -> skin, D-041). GLM/spdlog/nlohmann-json usage stays internal —
  never in public headers (headers expose only std types and PMSDK types).

## ABI / API strategy

- The **C API (`include/PMSDK/CAPI/`) is the only stable ABI boundary**: opaque handles,
  status-code returns, `PM_GetLastError()` for details. No C++ types, no exceptions cross it.
- C++ headers are a convenience for native consumers; ABI stability is not promised for them.
- Version handshake: `pmsdk::GetVersion()` (runtime) vs `pmsdk::kHeaderVersion` (compile time);
  the C API will expose `PM_GetVersion()`.
- Export macro: `PMSDK_API` in `include/PMSDK/Core/Export.h` (the only permitted macro family
  besides build-injected version constants).

## Error handling

- Internal code may use exceptions, but they never cross the DLL boundary.
- Every public API call returns a status; detailed messages retrievable per-thread.
- Never crash: all inputs validated at the API boundary.

## Design rules (from spec)

PImpl where appropriate; no globals/singletons/static mutable state; prefer `constexpr`,
`std::span`, smart pointers, RAII; thread-safe subsystems; low-allocation, cache-friendly,
SIMD-ready data layouts.

## Build architecture

- Single library target `pmsdk` (output name `ProjectionMappingSDK`), shared by default,
  static via `BUILD_SHARED_LIBS=OFF` (consumers then get `PMSDK_STATIC` automatically).
- Hidden symbol visibility on non-Windows; only `PMSDK_API` symbols exported.
- vcpkg manifest with per-milestone features (`tests` → gtest; later `calibration` → OpenCV)
  so consumers don't pay for dependencies they don't use.
- Presets: Ninja debug/release (default, Clang, GCC variants) + `vs2022` generator preset.

## Directory map

```
include/PMSDK/<Module>/   public headers, namespace pmsdk
src/<Module>/             implementation (+ internal headers, not installed)
tests/<Module>/           GoogleTest suites mirroring module layout
examples/                 NativeExample now; Unity/Unreal wrappers at M13/M14
cmake/                    PMSDKCompilerOptions.cmake, package config template
```

## PMTrack - tabletop perception module (2026-12-17, D-060 skeleton; D-061 core)

**Purpose.** PMTrack is the native perception module for PMArtGen (top-down projector + OAK camera tabletop): it turns
camera frames into tracked tabletop objects (cards, books, molds) in table coordinates. Independent product/DLL like
HoloTrack (D-029): target `pmtrack`, output `PMTrackSDK`, no link to `pmsdk`. Option `PMTRACK_BUILD` (default OFF).
Design: PMArtGen repo `docs/02_Implementation_Plan.md` section 3 (PMTrack), section 3.6 (C API); cards M1-07 (skeleton),
M1-08, M2-02, M2-08, M2-12 (core pieces below), M2-01 (device) onward in `docs/04_Task_Breakdown.md`.

**Layout (HoloTrack convention: public headers in the shared `include/` root).**
```
include/PMTrack/Core/{Export,Version,Result,Log}.h   PMTRACK_API macro; module version 0.1.0; Result (ok+message); logging
include/PMTrack/C_API/{Types.h,TrackerAPI.h}         the stable C ABI (pmt_* functions, POD structs)
include/PMTrack/Calib/{Lens,RigProfile,TableFrame,ReadabilityMap}.h
include/PMTrack/Catalog/Catalog.h
include/PMTrack/Pipeline/{Frame,SyntheticFrameSource,FrameRing,SnapshotBuffer,StatsCollector,TrackerCore}.h
pmtrack/src/{Calib,Catalog,Core,Pipeline}/*.cpp      C++ logic, built into the static library `pmtrack_core`
pmtrack/src/C_API/TrackerAPI.cpp                     the exported C API (links pmtrack_core into PMTrackSDK)
pmtrack/tools/catalog_check.cpp                      pmtrack_catalog_check <dir> (exit 0 valid / 1 invalid / 2 usage)
pmtrack/tests/                                       GoogleTest + fixtures in tests/data (rig profile, v1 catalogue, broken samples)
```
Dependencies: standard library, threads and nlohmann-json (already in vcpkg.json). No DepthAI, no OpenCV (D-061).

**C API conventions (same as HoloTrack).** Flat C, opaque `pmt_tracker_t*` with create/destroy (destroy ignores null),
`pmt_status_t` return codes, per-thread last-error string (`pmt_get_last_error`, never null), fixed-width POD structs
with fixed char arrays (no pointers in structs), 32-bit enums, no exceptions across the boundary (catch-all ->
`PMT_ERROR_UNKNOWN`), bounded NUL-terminated string copies. No events: consumers diff consecutive snapshots. Struct
sizes/offsets are pinned in `LayoutTests.cpp` because the C# P/Invoke binding mirrors them byte for byte.
Added in the core cards (existing layouts unchanged): `pmt_tracker_get_stats_ex` + `pmt_stats_ex_t` (p50/p95),
`pmt_tracker_copy_debug_image` + `pmt_image_t`, `pmt_tracker_reload_rig`, `pmt_log_configure`, `pmt_log_set_callback`.

**Rig and table frame (M1-08).** `pmt::RigProfile::Load` parses `pmartgen.rig/1` with nlohmann-json and reports
`<file>: <field path>: <problem>`; required fields follow `rig.schema.json`, transforms are checked to be rigid.
Convention `T_a_b` maps FROM a INTO b (row-major, mm); camera/projector frames are OpenCV; table frame origin at the
play-surface centre, +Z up. `pmt::Lens` (header-only) implements pinhole, `opencv-5` and `opencv-rational-14` (k1..k6,
p1, p2, thin prism s1..s4; tilt not supported) with a damped-Newton undistort. `pmt::TableFrame` converts pixel <-> ray
<-> table-plane point (any plane height) <-> pixel. `pmt::ReadabilityMap` (C5) is a grid (`readability.cellMm`, default
10 mm) of local mm/px (worst axis, 1/sigma_min of the table-mm -> pixel Jacobian); `minGlyphMm = pxNeeded (24) x mm/px`.
The primary camera is CAM_B (glyph/depth camera), else CAM_A. `pmt_config_t.rigProfilePath` is loaded at
`pmt_tracker_create` (failure: null handle + message naming file and field); `pmt_tracker_reload_rig` re-reads it and
returns `PMT_ERROR_CALIBRATION` on failure, keeping the previous profile.

**Pipeline (M2-02).** `IFrameSource` (Open/Close/Read) produces `Frame`s (depth mm + IR, device and host timestamps);
`SyntheticFrameSource` generates a deterministic scene at N fps and is selected by `replayPath` = `"synthetic:"` (optional
`synthetic:fps=60,w=64,h=48,depthEvery=1,irEvery=2`). The live device and recorded replay still return `PMT_ERROR_DEVICE`
(M2-01). Capture thread: source -> `FrameRing` (3 slots, drop-oldest, drop counter, preallocated). Perception thread:
ring -> placeholder perception -> `SnapshotBuffer` (two buffers, per-buffer sequence lock, atomic front swap; readers
never block, never see a torn snapshot) -> `pmt_tracker_get_objects`/`latest_seq`. `StatsCollector`: fps per stream
(0.5 s windows), perception ms and device-to-snapshot latency p50/p95 over the last 256 frames, dropped frames, device
state. No heap allocation per frame after the first frames (tested with a counting global allocator). Start/stop/restart
is repeatable; stop publishes an empty snapshot; the snapshot sequence is monotonic across restarts.

**Logging and debug images (M2-12).** `pmt::log` reuses the SDK vocabulary (`pmsdk::LogLevel`, `pmsdk::LogCallback` from
`PMSDK/Core/Log.h`) without linking pmsdk, plus a rotating daily file sink `<dir>/pmtrack-YYYYMMDD.log` (default dir
`logs/`, 7 days kept, purge by the date in the name). Opt-in via `pmt_log_configure`/`pmt_log_set_callback`, like the
SDK logger. Device and calibration events log at info, track state transitions at debug. `pmt_tracker_copy_debug_image`
returns the latest depth/IR/height image (8-bit grayscale, `w*h` bytes, buffer sizes validated, size query with null
buffer); colour is reserved for the live device.

**Catalogue (M2-08).** `pmt::Catalog::LoadDir` loads `<dir>/*/object.json` (`pmartgen.object/1`), reports
`<type>/object.json: <field>: <problem>` for every broken file, rejects duplicate type ids and duplicate glyph ids across
types, and builds glyph id -> (typeId, team, instance). `pmtrack_catalog_check <dir>` wraps it for CI.
`pmt_config_t.cataloguePath` (optional) is loaded at create.

**Status.** Not yet present: device source (DepthAI, M2-01), real perception/tracking, OSC output, recording,
`CalibrationAPI.h`/`RecorderAPI.h`, the service and the C# binding.

**Build/CI.** `cmake --preset <p> -DPMTRACK_BUILD=ON`; tests `pmtrack_tests` run in the normal `ctest`. CI configures
the matrix with `-DPMTRACK_BUILD=ON`.
