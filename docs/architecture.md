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

## PMTrack - tabletop perception module (2026-12-17, D-060; skeleton)

**Purpose.** PMTrack is the native perception module for PMArtGen (top-down projector + OAK camera tabletop): it turns
camera frames into tracked tabletop objects (cards, books, molds) in table coordinates. Independent product/DLL like
HoloTrack (D-029): target `pmtrack`, output `PMTrackSDK`, no link to `pmsdk`. Option `PMTRACK_BUILD` (default OFF).
Design: PMArtGen repo `docs/02_Implementation_Plan.md` section 3 (PMTrack), section 3.6 (C API); cards M1-07 (this
skeleton), M2-02 (threading/snapshots) onward in `docs/04_Task_Breakdown.md`.

**Layout (HoloTrack convention: public headers in the shared `include/` root).**
```
include/PMTrack/Core/{Export.h,Version.h}      PMTRACK_API macro; module version 0.1.0
include/PMTrack/C_API/{Types.h,TrackerAPI.h}   the stable C ABI (pmt_* functions, POD structs)
pmtrack/src/C_API/TrackerAPI.cpp               implementation (stdlib only)
pmtrack/tests/{ApiTests,LayoutTests}.cpp       GoogleTest: behaviour + ABI layout pins
```

**C API conventions (same as HoloTrack).** Flat C, opaque `pmt_tracker_t*` with create/destroy (destroy ignores null),
`pmt_status_t` return codes, per-thread last-error string (`pmt_get_last_error`, never null), fixed-width POD structs
with fixed char arrays (no pointers in structs), 32-bit enums, no exceptions across the boundary (catch-all ->
`PMT_ERROR_UNKNOWN`), bounded NUL-terminated string copies. No events: consumers diff consecutive snapshots. Struct
sizes/offsets are pinned in `LayoutTests.cpp` because the C# P/Invoke binding mirrors them byte for byte.

**Skeleton status.** Working: version, last error, `pmt_config_default`, create (copies + validates the config)/destroy,
argument validation of `get_objects`/`get_stats`. Stubs: `start`/`stop` return `PMT_ERROR_DEVICE` ("not implemented in
skeleton"), `latest_seq` 0, `get_objects` count 0, `get_stats` zeros. Not yet present: device source (DepthAI),
perception, tracking, OSC, recording, `CalibrationAPI.h`/`RecorderAPI.h`, the service and C# binding. The skeleton has
no DepthAI or OpenCV dependency; those join the module only in the cards that need them.

**Build/CI.** `cmake --preset <p> -DPMTRACK_BUILD=ON`; tests `pmtrack_tests` run in the normal `ctest`. CI configures
the matrix with `-DPMTRACK_BUILD=ON`.
