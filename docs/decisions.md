# Decisions — ProjectionMappingSDK

Format: D-NNN date — decision — rationale.

## D-001 2026-07-10 — vcpkg vendored as git submodule

`third_party/vcpkg` submodule instead of requiring a global vcpkg install. Self-contained
clones, CI bootstraps the same revision, `builtin-baseline` pinned to the submodule commit
(`97b19caab97ab0c8d36c93230046c8c45fcd41d0`) so dependency versions are reproducible.

## D-002 2026-07-10 — Dependencies gated behind vcpkg manifest features

`tests` feature → gtest now; `calibration` feature → opencv4 at Milestone 9. Keeps first
configure fast and lets consumers skip heavy deps. Core deps (spdlog, nlohmann-json, glm)
join the default dependency list only in the milestone that first uses them.

## D-003 2026-07-10 — Hand-written export header + CMake-injected version constants

`PMSDK_API` in `Core/Export.h` (no `generate_export_header` — keeps installed headers plain).
Version single-sourced from `project(VERSION)`; CMake injects `PMSDK_VERSION_*` defines and
`Version.cpp` `static_assert`s them against `kHeaderVersion` so header/CMake drift breaks the
build instead of shipping.

## D-004 2026-07-10 — Ninja-first presets; VS2022 preset retained per spec

Default presets use Ninja (works with MSVC from a developer prompt, Clang, GCC). `vs2022`
generator preset kept because the spec requires VS2022 support. Local dev machine runs
VS 2026 (v18) — Ninja + vcvars covers it since CMake 3.28 has no VS18 generator.

## D-005 2026-07-10 — Unified runtime output directory

All DLLs/EXEs land in `<build>/bin` so GoogleTest discovery and test runs find
`ProjectionMappingSDKd.dll` without PATH games on Windows.

## D-006 2026-07-10 — C API is the only stable ABI

C++ headers are for native convenience; ABI stability promised only for `PMSDK/CAPI`
(opaque handles + status codes, Milestone 10). Blocks exceptions/STL types at the boundary.

## D-007 2026-07-10 — codex-aider-bridge pipeline skipped this session

Bridge MCP server + code-review-graph not installed on this machine; user chose
"skip bridge". Milestone 1 implemented directly. Revisit if bridge gets installed.

## D-008 2026-07-10 — Logging is a zero-dependency callback facade; spdlog deferred

The SDK contract is "host receives log lines via registered callback; SDK never writes to
stdout/stderr/files itself". That needs no sink library. spdlog joins only when the SDK
itself needs sinks (file logging in Utilities) — public headers would never expose it anyway.

## D-009 2026-07-10 — Export pattern: per-method PMSDK_API, classes not dllexported

Whole-class `__declspec(dllexport)` with `std::unique_ptr<Impl>` members triggers MSVC C4251
under `/W4 /WX`. Instead each public method is individually exported; PImpl members stay
private, destructors are exported so Impl destruction happens inside the SDK binary.
Consequence: C++ layer assumes same-toolchain consumer (documented in D-006); the C API
remains the mixed-toolchain boundary.

## D-010 2026-07-10 — Handles are 64-bit generation+index with shared_ptr storage

`detail::HandleRegistry<T>`: high 32 bits generation, low 32 bits slot index; generation
bumps on Remove so stale handles fail lookup instead of aliasing reused slots. Lookup
returns `shared_ptr` so a concurrently-removed object stays alive for the caller. 0 is
never valid. Internal header (`src/Core/`), not installed.

## D-011 2026-07-10 — thread_local last-error is the sole exception to "no static mutable state"

C APIs need errno-style `PM_GetLastError`. Per-thread `Status` storage
(`detail::SetLastStatus/LastStatus/ClearLastStatus`) is function-local `thread_local`,
internal-only, not exported. Tests compile `LastError.cpp` directly into the test binary
since the symbols are hidden in the DLL.

## D-012 2026-07-10 — Hand-rolled public Math types

The public Math types (`Vector2/3/4`, `Matrix4`, `Quaternion`, `Transform`, etc.) are hand-rolled as simple `constexpr`-friendly value types rather than backed by `glm`. This avoids PImpl allocations overhead for small math types and keeps `glm` strictly out of the public API per the design guidelines.

## D-013 2026-07-10 — Column-Major Matrix4

## D-014 2026-07-10 — Fixed Vertex Layout

To keep the initial scope manageable while avoiding complex flexible vertex formats, `Vertex` is defined as a fixed interleaved struct with `Position`, `Normal`, `UV`, and `Color`. This is highly optimized for cache locality and suits 99% of projection mapping use cases.

## D-015 2026-07-10 — PImpl in Geometry Classes

Complex Geometry classes (`Mesh`, `BVH`, `KDTree`) utilize the PImpl (Pointer to Implementation) idiom to hide dynamically sized STL containers like `std::vector` from the ABI boundary, adhering strictly to D-009 to avoid MSVC C4251 warnings.

## D-016 2026-07-10 — Separation of Static and Dynamic Meshes

To balance rendering performance and editing flexibility, we provide two separate mesh representations: `Mesh` (highly optimized, linear buffers, ideal for rendering/drawing) and `DynamicMesh` (Topology-aware, allows vertex/face addition and removal, adjacency queries, ideal for interactive editing tools). Users manipulate the `DynamicMesh` and bake it to a `Mesh` for final rendering.

## D-017 2026-07-10 — Warp Node Hierarchy

The projection mapping structure uses a hierarchical Scene Graph for warped surfaces (`WarpNode`). Each node has a local transform and an optional `DeformationField` (Bezier or Grid warp). This mimics the standard slice-grouping mechanisms found in Resolume Arena and MadMapper, allowing complex grouped spatial transforms applied on top of individual deformations.

## D-018 2026-07-13 — C-API exposure of Mesh getters and BlendConfig

To support visual tooling and interactive sample applications (like the Unity setup wizard in Milestone 15), we extended the C-API to allow reading warped geometry back to the host environment (`pmsdk_mesh_get_vertices`). Although the SDK is primarily designed to push rendering output, exposing these getters is necessary for engine-agnostic preview capabilities.

## D-029 2026-07-21 — Head-tracked holographic system ships as an independent SDK/DLL (HoloTrackSDK)

The head-tracked holographic projection feature is a **separate product** from the projection
mapping SDK, delivered as its own DLL (`HoloTrackSDK.dll`, namespace `holotrack`, Unity
package `com.viitorx.holotrack`) that has **zero runtime dependency** on
`ProjectionMappingSDK.dll`. Rationale: the two capabilities are orthogonal — a customer can
run a head-tracked hologram without projection mapping, and vice-versa. Coupling them into
one DLL would force every projection-mapping consumer to carry the DepthAI/OAK dependency
and would let one product's ABI churn break the other.

- **Same repo, separate target.** Lives in this repo (`include/HoloTrack`, `holotrack/src`,
  `holotrack/tests`, top-level `add_subdirectory(holotrack)`), shares CI and the header-only
  `pmsdk::Math` types (constexpr value types, no link — so reuse costs nothing and adds no
  runtime dependency). It does **not** link `pmsdk`.
- **Own C-API** (`include/HoloTrack/C_API`) following the same rules as PMSDK's (D-006):
  opaque handles, status-code returns, `HT_GetLastError`, no C++/STL/exceptions across the
  boundary.
- **Composition happens in the consumer**, not by linking DLLs: the Unity scene feeds the
  tracked head pose into the content camera, whose output the (separately installed)
  projection-mapping package then warps/blends. Neither SDK knows about the other.

## D-030 2026-07-21 — Holographic render uses off-axis generalized perspective, not camera translation

The spec (§7/§8) lists "move the virtual camera / movement multiplier / clamp / dead zone",
which is a naive camera *translation*. That does not produce a geometrically correct
hologram: the illusion requires the rendered frustum to treat the physical display surface as
a fixed window and the tracked eye as the projection centre — i.e. an **asymmetric off-axis
projection** (Kooima 2008, "generalized perspective projection"). The camera's near/far
planes stay parallel to the wall; only the frustum skews toward the eye. This is the same
off-axis construction already used game-side by `PMSDKStereoContentRig` for the two-projector
wall (D-026), reimplemented here as pure math (`holotrack::OffAxisProjection`: 4 world-space
display corners + eye position → view + projection `Matrix4`). The spec's
movement-multiplier / clamp / min-max / dead-zone become a **safety + tuning layer** applied
to the tracked eye position before it feeds the frustum, not the core model.

## D-031 2026-07-21 — Spatial person-detection first; pose estimation is a pluggable refinement

Per the spec's own priority (Person Detection → Pose → Stereo Depth), v1 derives the head
position from **on-device spatial person detection** (OAK MobileNet-SSD spatial network:
2D bbox + metric XYZ from stereo depth). The head estimate is the bbox top-centre lifted by a
fraction of the detected body height, at the detection's spatial Z. This always yields a
`Vector3 HeadPosition` and needs no fragile face/pose network to be present. Pose estimation
(nose/eyes/neck) is defined behind the same `Detection` type (optional keypoints) and consumed
by `HeadEstimator` as a **more accurate refinement when available**, with graceful fallback to
the bbox+depth+height estimate — matching the spec's "if pose fails, use torso/centroid/height"
requirement. This keeps the fastest path to a working hologram and defers the heavier pose
blob integration without changing the tracking/filter/render pipeline above it.

## D-032 2026-07-21 — Pure tracking logic is hardware-free; OAK/DepthAI I/O is feature-gated

Mirrors D-002 (OpenCV confined to Calibration behind the `calibration` vcpkg feature). All of
HoloTrack's decision logic — filters (exponential / One-Euro / Kalman), the
Searching→Tracking→Prediction→Lost state machine, active-viewer selection + hysteresis, head
estimation, OAK→world coordinate transform, off-axis projection — is **pure C++ with no camera
or DepthAI dependency**, fully unit-tested against synthetic detections. Only the concrete OAK
device source (`holotrack::OakDevice`, DepthAI pipeline on a background thread) sits behind a
new vcpkg feature `depthai`; detections reach the tracker through an `IDetectionSource`
abstraction, so a `SimulatedSource` / recorded source drives development and CI with no
hardware (the same no-hardware strategy used for calibration auto-align, D-021). The DLL and
its entire test suite build green with DepthAI absent.

## D-035 2026-07-23 — A phone (ARCore 6DoF) is a pluggable head-tracking SOURCE, not a camera replacement

Prompted by "can I use my Samsung S21 as the tracker instead of the OAK face/person detection?"

Decision: support a phone as a **worn/held 6DoF source** via ARCore visual-inertial odometry,
implemented as a new `IHeadTrackingSource` (`PMHTPhoneSource`) that streams the phone's own world
pose to the PC — NOT as a fixed camera that face-tracks the viewer. Rationale:

- The head-tracking pipeline was deliberately built around a pluggable `IHeadTrackingSource`
  (sim / OAK). A phone pose stream is just a third source; it emits the head position directly
  (no detection/selection/estimation) and reuses the tracker's smoothing + prediction. Zero
  native/DLL change.
- ARCore gives metric, low-drift 6DoF *position* (camera+IMU fusion); the phone's raw IMU alone
  gives only orientation (position integration drifts). So ARCore is the requirement, not "the
  phone's sensors."
- **Worn, not fixed.** As a FIXED face-tracker the S21 loses to the OAK: it has no ToF and (base
  model) no UWB, so head distance would be ML-estimated, not measured. Its advantage is only in
  the *worn* role, where it reports its own precise pose.
- **Not a replacement for device-free installs.** The camera path's value is that the viewer
  wears nothing; the phone must be head-mounted to equal eye position (hand-held wobbles). So the
  phone is for development/testing, single-user/controlled experiences, and OAK ground-truth —
  complementary to, not a substitute for, the OAK in public installs.
- Coordinate alignment reuses the existing OAK→world calibration mechanism
  (`HeadTrackingConfig.calib*`): ARCore's arbitrary session frame → the wall/world frame via a
  rigid transform from a known reference.

Scope in docs/tasks.md ("HoloTrack — phone (ARCore 6DoF) head-tracking source").

## D-033 2026-07-22 — HoloTrack DepthAI resolves as an external CMake package by default

Live H4 work on the OAK-D-PRO-W-97 showed the camera is connected and calibrated
(OAK Viewer reports MXID `14442C10F143D3D200`, product `OAK-D-PRO-W-97`), but this repo's
pinned vcpkg baseline has no `depthai` port. Enabling `HOLOTRACK_WITH_DEPTHAI` previously
forced `VCPKG_MANIFEST_FEATURES=depthai`, so configure failed before CMake could find any
external Luxonis SDK install.

Decision: `HOLOTRACK_WITH_DEPTHAI=ON` means "compile the real OAK source", and
`find_package(depthai CONFIG REQUIRED)` resolves DepthAI from `CMAKE_PREFIX_PATH` or a normal
CMake package location. The vcpkg manifest feature is only appended when
`HOLOTRACK_DEPTHAI_USE_VCPKG=ON`, for machines that provide a custom/updated vcpkg registry or
overlay port. This matches Luxonis' C++ integration model (install `depthai-core`, then consume
`depthai::core` through `find_package`) and avoids making all developers depend on an absent
port.

Added `holotrack_oak_smoke`: a native executable that starts `ht_oak_*`, polls the device for a
short window, and prints frame/detection counts. It is intentionally not a CTest because it
requires hardware, valid model blobs, and exclusive device access. Close OAK Viewer before using
it; its logs show it owns/runs a DepthAI pipeline while open.
## D-034 2026-07-21 — A depth camera (OAK-D) is a 3D-mapping enabler, not a flat-wall quality upgrade

(Renumbered from D-029 on merge into the HoloTrack branch, which had already taken D-029..D-033.)

Prompted by "will adding OAK-D-PRO-W support enhance our current results?" Verified answer:
for the current flat-wall, 2D-homography blend — **no.**

The current auto-align recovers a planar camera→projector homography from Gray-code
correspondence; on a plane that fit is exact and already sub-pixel (0.55 px on real
hardware, over ~1,500 RANSAC inliers). The visible seam is bounded by projector focus,
lens quality, and light spill — physical factors a better *camera* does not change. A
higher-res / global-shutter / depth sensor would shrink the reported reprojection number
without changing what lands on the wall. The OAK's differentiators are unused by this
pipeline: depth (2D homography ignores it), active IR (we decode *visible* projected
light), global shutter (the sweep is static).

The one real flat-wall pain point — webcam auto-exposure equalizing the white/black
references (forcing lights-off) — is a property of exposure *control*, not depth, and is
addressed by the D-025 follow-up (C-API exposure lock) on any controllable camera far more
cheaply than by adopting a DepthAI device.

Where a depth camera IS the right tool: **non-planar** targets — curved/irregular walls
and twin-free object mapping — where the homography assumption breaks and a metric 3D
reconstruction is genuinely required. That is a feature project (DepthAI capture source +
metric calibration + structured-light triangulation + 3D→warp), scoped in
docs/tasks.md ("Depth-camera 3D / curved-surface mapping"), with the OAK-D-PRO-W as the
reference sensor. Decision: do not adopt the OAK to chase flat-wall numbers; adopt it only
when curved-surface / 3D-scan mapping is greenlit, and treat it as that milestone's sensor.

Verified on the machine (2026-07-21): the OAK-D enumerates as `Movidius MyriadX`
(DepthAI/XLink), not UVC; OpenCV `pmsdk_decoder` cannot open it (indices 0–6 all fail),
confirming it needs either Luxonis UVC mode (plain 2D, no depth benefit) or a native
DepthAI source (to use depth).

## D-028 2026-07-21 — Per-region black-level uplift is the additive twin of luminance comp

The residual seam that luminance compensation (D-027) explicitly could NOT fix: on dark
content a bright, slightly-yellow band sits over the projector overlap. Cause — projectors
cannot emit true black; each leaks a floor at signal 0, and in the overlap BOTH floors add,
so overlap black ≈ 2× a single projector's black. It is an ADDITIVE offset, so it dominates
near-black content and vanishes on bright content (observed on the real wall). A multiply
(the luminance gain) can't touch it: gain × 0 = 0.

Fix — "black-level uplift": you can't remove the overlap's extra light, so raise every
other region's black UP to match it; the whole wall then sits at one uniform, slightly-grey
floor (the eye accepts a uniform grey far more readily than a bright band). Same architecture
as D-027, additive instead of multiplicative:

- **Measurement is (again) free.** The sweep already captures an all-BLACK frame per
  projector for the shadow-mask gate; that frame IS each projector's per-pixel floor. Now
  retained on `PMSDKAutoAlign.Result.Black` alongside `.White`.
- **Pure core.** `PMSDKBlackLevelCompensation.Compute`: in camera space, count how many
  projectors cover each pixel (`litCount`) and the summed floor there; the uplift target is
  the high percentile of that summed floor (the overlap). Per projector, the deficit to the
  target — `max(0, target − Σ floor) / litCount` — is converted to a signal lift by dividing
  by that projector's own black→white span, then scattered into raster space. In the overlap
  the summed floor already ≈ target so the lift is ~0; single-projector regions carry the
  full lift. Correct even with unequal projector blacks (the deficit form, not an equal
  share, avoids overshoot).
- **Apply.** `_BlackLiftTex` in `PMSDK/UnlitWarp`, sampled by the same raster UV1 as the
  gain map, applied at the black-level stage as `c = c·(1−lift) + lift`. `PMSDKMeshWarp`
  writes UV1 when either map is active.
- **Persistence / opt-in / revert:** identical to D-027 (`PMSDKGainCodec`,
  `AutoBlackLevelAfterAlignAll` default OFF, disable the surface's `PMSDKBlackLevelLift`).

Scope: the captures are single-channel luminance, so this flattens the band's BRIGHTNESS
(the dominant artifact). A residual colour tint of the lifted floor is left to a
per-projector `PMSDKColorCorrection` offset; measured per-channel tint would need an RGB
capture (future).

## D-027 2026-07-21 — Camera-measured luminance compensation reuses the white sweep capture

Projector vignetting (bright centre, dim edges) means a soft-edge blend overlap is the sum
of both projectors' DIMMEST edges, so even a perfect 1/γ alpha ramp leaves a visible band
on the real wall (observed 2026-07-17, D-025 run). Gamma tuning cannot fix a *spatial*
brightness difference — it must be measured.

Design (Unity-side, no native change — the apply path is a shader multiply):

- **Measurement is free.** The auto-align sweep already captures an all-white frame per
  projector for the shadow-mask contrast gate (`PMSDKAutoAlign`). That frame IS a picture
  of each projector's wall luminance; it is now retained on `PMSDKAutoAlign.Result.White`.
- **Pure core.** `PMSDKLuminanceCompensation.Compute` (same testable contract as
  `PMSDKAutoBlend`) scatters each lit camera pixel's luminance into its projector-raster
  bin via the Gray-code correspondence, fills unmeasured bins by dilation, box-blurs out
  webcam noise, then derives `gain = target / measured` where `target` is a robust-min
  (percentile) of pooled luminance across ALL projectors. A *global* target flattens every
  projector to the same absolute level, so both single-projector regions and blend overlaps
  (α_A·T + α_B·T = T under the partition-of-unity ramp) land at one uniform brightness.
- **Dim only.** target ≤ every measured value ⇒ gain ≤ 1; a `gainMin` floor caps how far a
  bright region may be dimmed, guarding against a noisy-dark target over-dimming everything.
- **Raster-space apply.** A per-projector `_GainTex` is multiplied in `PMSDK/UnlitWarp`
  after the blend ramp, before colour-correct. It is sampled by UV1 = the warped vertex
  raster position (D-020: `position = gridwarp(uv)` on the [0,1]² quad), so the vignette
  stays locked to the physical projector as the warp changes. `PMSDKMeshWarp` only writes
  UV1 while a `PMSDKLuminanceGain` map is active, so the common path pays nothing.
- **Persistence.** The map is quantized to 1 byte/cell + base64 in the calibration JSON
  (`PMSDKGainCodec`) — 8 bits over the 0.5..1 usable range is sub-visible, and a 96² map
  stays ~12 KB instead of a giant float array.
- **Opt-in.** `AutoLuminanceAfterAlignAll` defaults OFF (unlike auto-blend): it is a new,
  more aggressive correction on a hardware-verified pipeline, and each surface's
  `PMSDKLuminanceGain` can be disabled to revert instantly.

Explicitly out of scope: the doubled projector-black glow on dark content (a separate
per-region black-level item; `_BlackLevel` is still only a uniform floor).

## D-026 2026-07-17 — Blended stereo (SBS 3D) splits eyes at the content RT and re-packs AFTER the warp

Client has a side-by-side stereoscopic video and DLP-Link projectors that support 3D SBS;
they want depth on the blended two-projector wall (glasses, DLP-Link sync verified stable
across both projectors in the overlap before any code). The pipeline question: where do the
two eye views split, and where do they re-merge relative to the warp/blend stage?

Decision: split the eyes at the CONTENT source (two RenderTextures — either a parallel L/R
camera pair, or the two halves of an SBS texture), run the EXISTING warp surface once per
eye (swap only the source texture via a MaterialPropertyBlock), and re-pack the two fully
warped+blended images into a single side-by-side display frame as the very LAST step (a
`PMSDK/StereoPack` blit). The projector's 3D SBS mode stretches each half ×2, so
squeeze-then-stretch round-trips and the calibration geometry inside each eye is preserved
bit-for-bit.

Why this ordering:
- **Calibration applies to both eyes for free.** One surface, one corner pin, one edge
  blend renders both eyes; there is nothing to keep in sync between eyes and no second
  calibration. Splitting eyes AFTER the warp (e.g. two warp surfaces per projector) would
  double the calibration surface count and let the eyes drift.
- **Blend and stereo are orthogonal.** Each projector's composer samples its own content
  slice of each eye texture, so the split-slice blend logic is unchanged; edge-blend ramps
  still sum across the overlap, per eye.
- **Calibration stays runnable with 3D mode left ON.** In calibration mode the composer
  does full mono passthrough; when a test pattern or Gray-code sweep takes over the surface
  material, the composer packs that pattern IDENTICALLY into both halves — so the projector
  decodes the sweep correctly without toggling out of 3D SBS mode. This matters on site:
  the operator never has to touch the projector OSD between calibrating and showing content.
- **Parallel eyes, not toe-in.** Eye cameras are offset laterally with an asymmetric
  frustum shift (off-axis projection) so both eyes agree at the zero-parallax plane (the
  wall). Toe-in (rotating the cameras inward) would introduce vertical parallax at frame
  edges — uncomfortable and wrong for a flat wall.

Cost owned: SBS halves each eye's horizontal resolution (960 native columns) — inherent to
the format, not the pipeline. The per-eye double render is one extra quad blit per projector
per frame — negligible.

Lives game-side for now (`PMSDKStereoContentRig`, `PMSDKStereoComposer`,
`PMSDK/StereoPack` in the nested repo, `SBS` branch). Candidate to upstream into the package
once hardware-proven with glasses. Editor-verified (0.00 px disparity at zero-parallax,
crossed disparity with correct sign at 2 m); NOT yet verified on the wall with glasses.

## D-025 2026-07-17 — Real-room auto-align needs consensus fitting and shared-canvas targets

First run on physical hardware (2× UST projectors, one wall, Logitech C270) exposed two
gaps in the P3 auto-align design that simulation could never show.

(1) **Consensus fitting.** Ultra-short-throw projectors spill decodable light onto the
floor and ceiling. Those pixels pass the shadow mask and decode into perfectly VALID
correspondences — but they lie on different planes than the wall, so the single
least-squares homography inside `PMSDKAutoAlign` is poisoned wholesale (measured reproj
100–2700 px where the sim gave 0.39 px). A RANSAC consensus fit over the same
correspondence set (300 iterations, 4-point samples, ~0.02 raster-normalized inlier
tolerance) recovers RMS 0.55 px with ~half the points rejected as off-wall spill.
Robust fitting is not an optimization here; on real walls it is a correctness
requirement. Currently implemented game-side (`PMSDKWallCanvasAlign` in the nested
repo); should be upstreamed into `PMSDKAutoAlign` as the default fit.

(2) **Shared-canvas targets.** Null-target align recovers each projector's own footprint
individually — correct per projector, but N projectors on one wall then each map their
full raster onto their own throw, and the split-slice content does NOT meet in the
overlap. The multi-projector case needs one wall canvas (outer corners of the union of
observed quads, projectively parametrized) and per-projector targets equal to each
content slice of that canvas (slice bounds = the split-slice material scale/offset).
With that, blend bands coincide by construction and the analytic blend width
(overlap/slice) is exact — no measured auto-blend needed on a flat wall.

Also codified from the same run: during any sweep, blank all other projectors, freeze
animated content, and hide overlay badges (all three contaminate the decode); settle
must cover projector input lag + webcam exposure + USB buffering (hundreds of ms — use
generous `SettleFrames`, ideally time-based); room lights off (webcam auto-exposure
otherwise equalizes the white/black references).

## D-024 2026-07-16 — Projector-pose calibration solves against Unity's camera, not OpenCV

Object mapping needs the virtual projector camera's pose+FOV to match the real projector
so the virtual twin overlays the physical object. Rather than expose OpenCV
`solvePnP`/`calibrateCamera` extrinsics through the C API (which the C API does not
currently return) and then convert OpenCV↔Unity coordinate conventions, the solve is done
directly in managed code as reprojection minimization over Unity's own
`Camera.WorldToViewportPoint` (`PMSDKPoseSolver`, Levenberg–Marquardt over
[posXYZ, eulerXYZ, fov] with a numeric Jacobian). This removes the coordinate-conversion
class of bugs, needs no native rebuild, and is fully sim-verifiable. Verified closed-loop:
noise-free recovery is exact (0 px, exact pose/FOV); with 0.5% marking noise, ~3 px
reprojection / 0.03 m / 0.3° FOV. Trade-off: needs a rough initial pose (operator aims the
projector cam near the object first) and is iterative, not closed-form — fine for a
one-time on-site calibration. `PMSDKProjectorPoseCalibrator` drives the workflow (place
anchors on the twin → mark each in the output → solve → apply); fine registration then uses
corner-pin/grid warp as usual.

## D-023 2026-07-16 — Edge-blend ramp exponent is 1/projectorGamma (fixes the dark seam)

The projector shader blends in linear framebuffer space (output = content × alpha) and
two projectors' emitted light adds after each applies its ~2.2 display gamma. For the
overlap to sum to full brightness the ramps must satisfy alpha_A^γ + alpha_B^γ = 1, i.e.
alpha(x) = x^(1/γ). The native `EdgeBlend` Power curve computes `pow(x, gammaArg)`, so the
Unity `PMSDKEdgeBlend` now exposes **projector gamma** (default 2.2) and passes
`1/gamma` as the ramp exponent. Previously the default fed 2.2 straight in, giving
`pow(x,2.2)` — a visibly DARK seam (0.5^2.2×2 ≈ 0.43 at the centre). This was the cause of
the reported black strip. Black level is a uniform shader floor (`_BlackLevel`); true
per-region black-level compensation is future work. Per-channel gamma + gain/offset live
in `PMSDKColorCorrection`; output rotation/mirror in `PMSDKOutputTransform`; all fold into
the one `PMSDK/UnlitWarp` fragment pipeline.

## D-022 2026-07-16 — Corner pin is projective; grid warp is bilinear; they are distinct deformation modes

The 4-corner pin now uses a true homography (`DeformationType::Perspective`,
`Geometry::PerspectiveWarp`, Heckbert unit-square→quad map) instead of pushing 4 points
into a 2×2 bilinear `GridWarp`. Bilinear interpolation of 4 corners shears the texture
along the quad diagonal on any non-parallelogram (keystoned) quad — visibly wrong and not
what a projector/media-server corner pin does. Verified by unit test: perspective and
bilinear agree at the 4 corners but the mesh interior diverges (~0.17 at the midpoint of a
trapezoid).

The N×M `GridWarp` (bilinear per cell) remains the correct model for curved/irregular
surfaces and is now exposed at runtime (`PMSDKGridWarp` + calibration grid mode). The two
are mutually exclusive per warp node (a node has one deformation type): when a
`PMSDKGridWarp` is enabled it owns the node and `PMSDKCornerPin` yields. C API adds
`pmsdk_warpnode_get_perspectivewarp` + `pmsdk_perspectivewarp_set_corners` (deformation
type 3). See docs/unity-architecture.md §Warp modes.

## D-021 2026-07-16 — Camera auto-align uses a homography, not the native stereo triangulation

On-site auto-align (calibration P3) recovers a camera→projector planar homography from
Gray-code correspondence and maps target corners into the corner-pin. It deliberately
does NOT use `pmsdk_decoder_decode_and_triangulate`: that produces a metric 3D point
cloud but requires a fully calibrated camera AND projector (intrinsics + extrinsics),
which an on-site technician cannot supply quickly. A homography needs zero calibration,
matches the model the corner-pin already implements, and is sufficient for flat/quasi-flat
mapping surfaces. Gray decode is reimplemented in managed C# (bit-compatible with
src/Calibration/GrayCode.cpp) so the correspondence pipeline is deterministic and testable
without hardware. The native triangulation path remains for future true-3D calibration
onto complex geometry. Capture is abstracted (`IPMSDKCalibrationCamera`): a simulated
Unity-camera source ships now (works for virtual/LED-volume rigs and testing); the
physical webcam source needs a per-frame grayscale readback added to the C API
(`pmsdk_decoder_get_frame`). See docs/calibration-ux-design.md §9.

## D-020 2026-07-15 — Unity renders warped meshes in normalized raster space with orthographic projector cameras

The native warp engine's output contract is `position = gridwarp(uv)`: processed meshes
always land on a normalized [0,1]² XY quad, regardless of the input mesh's 3D pose. The
original Unity demo rig (3D planes + perspective projector cameras) therefore rendered the
warped quad edge-on — projector outputs were pure black in play mode. The Unity integration
now standardizes on: identity-rotation warp surfaces scaled to raster aspect (16:9, 1, 1),
orthographic projector cameras framing the unit quad, split-slice RT materials with an
overlap band, and the `PMSDK/UnlitWarp` shader (native edge blend writes vertex ALPHA only;
stock Unlit/Texture ignores it). Multi-display output requires `PMSDKDisplayActivator`
(Display.Activate is mandatory in standalone builds). See docs/unity-architecture.md §2–4.

## D-019 2026-07-13 — Direct SDK Camera Capture for Structured Light

Instead of requiring the host engine (Unity/Unreal) to capture WebCam frames, allocate large `Texture2D` memory on the main thread, and serialize/pass them to the SDK, we enabled the `GrayCodeDecoder` to directly bind to the physical camera hardware using OpenCV's `cv::VideoCapture`. This keeps memory and frame extraction strictly off the host's main thread, drastically improving performance.

## D-036 2026-08-20 — Single projector can host multiple independent skins

**Context.** One projector currently owns exactly one warp surface that samples a horizontal
slice of `Projection_RT`. Physical objects with several visible faces (box, prism, signage
cluster) need one projector with N independent content regions, each with its own geometry
and its own source (video, image, RT). Industry tools (Resolume slices, MadMapper surfaces,
TouchDesigner) all separate "geometry" from "content" and let one projector host many
"slices".

**Decision.** Introduce `PMSDKSkin` — one skin per content region — and lift the "one warp
surface per projector" invariant. A projector may host N skins, each a raster-space mesh
child of the projector's warp root, each carrying its own content-source binding.

Shape primitives in v1: Rectangle/Square, Ellipse/Circle, N-gon (up to 32 vertices), Freeform
polygon (up to 128 vertices). Three underlying warp paths keep the native SDK unchanged:

- **Rectangle/Ellipse** → existing `PMSDKCornerPin` (projective, `PerspectiveWarp`), with the
  ellipse cut by a shader mask (`_ShapeMask=1`).
- **N-gon/Freeform** → Unity mesh regenerated from the vertex list; no native warp; content
  mapped via axis-aligned bounding-box UVs.
- **Curved faces** → promote a skin to `PMSDKGridWarp` (existing).

**Alternatives considered.**

- *One composite RT per projector, sub-sampled by skins in shader.* Rejected — loses the
  per-skin corner-pin homography benefit; overkill.
- *Native composition node (`pmsdk_projector_composite`) to render N skins GPU-side.*
  Deferred — the per-skin overhead in Unity (one small mesh + one MPB per skin) is negligible
  at the scales expected here (tens of skins per projector). Revisit if a real workload
  needs it.

**Consequences.** The current single-warp-surface projectors continue to work unchanged
(a projector without any `PMSDKSkin` children uses the split-slice RT path as before).
Adding skins to a projector opts it out of the split-slice path — each skin brings its own
source. Native SDK unchanged for v1. Design: `docs/multi-skin-design.md`.

## D-037 2026-08-20 — Skin authoring lives in a dedicated scene; the artifact is a portable `PMSDKSkinSet`

**Context.** Authoring skins and playing back content are two different jobs done by two
different people (or at two different times). Coupling them into one scene forces content
authors to re-align geometry every time they change scenes, and forces tech-ops to know the
content pipeline. The industry pattern (MadMapper's mapping vs content mode, Resolume's
slice editor vs composition) separates them.

**Decision.**

1. Ship a **Skin Editor scene** (`PMSDKSkinEditor.unity`) in the package. Its job is drawing
   and stretching skins on live projector output — nothing else. It writes a `PMSDKSkinSet`
   asset and a JSON sidecar.
2. Any content scene loads a `PMSDKSkinSet` via a **`PMSDKSkinLoader`** component. At
   runtime the loader instantiates one `PMSDKSkin` per saved skin, with saved geometry /
   shape / mask / color. A separate `PMSDKSkinBindings` component (optional) binds content
   sources per skin ID; if omitted, the loader falls back to each skin's optional
   `defaultContent`.
3. The skin set is persisted as **both a ScriptableObject** (Unity-native reference) **and a
   JSON sidecar** (portable canonical form). The SO reads the JSON; the JSON is
   authoritative.
4. Skin set JSON files are kept **separate from `pmsdk_calibration.json`** — the
   calibration file continues to hold per-projector corner-pin + blend as today; skin sets
   are their own files (`pmsdk_skinset_<name>.json`). This keeps back-compat and lets a
   project version-control skin sets independently.
5. Ship the editor scene **in both channels**:
   - `Samples~/SkinEditor/SkinEditor.unity` — imported via UPM Package Manager > Samples.
   - `Tools > Projection Mapping > Generate Skin Editor Scene` — creates a local copy at
     `Assets/PMSDKDemo/SkinEditor.unity` (same pattern as the existing demo generator).

**Consequences.** One calibration is reused across many content scenes. Content authors
never touch geometry unless they want to. The skin set is a portable artifact — copy the
JSON to another machine and it works if the physical setup matches. The Skin Editor scene
becomes the canonical mapping surface. Design: `docs/multi-skin-design.md`.

## D-038 2026-11-06 — Skin App: one EXE, shared JSON, per-surface corner-pin applied before mesh processing

**Decision:** (a) The EXE contains the existing `SkinPlayback` (boot scene) and `SkinEditor`
scenes; a new code-built UGUI workspace/player replaces the IMGUI HUD. (b) Both modes share
`persistentDataPath/pmsdk_skinset_default.json`; the Player only rewrites `defaultContent`.
(c) Media lives outside the project as absolute paths: new `ImageFile` content mode + existing
`VideoUrl`; file picking via an own comdlg32 wrapper (no third-party package, Windows only).
(d) `PMSDKMeshWarp.Update` now calls `PMSDKCornerPin.ApplyToNative()` right before processing.

**Why (d):** every skin on a projector shares ONE native warp node. With Unity's interleaved
Update order each mesh was warped with the previous skin's corners, so the Box (3 faces)
preset rendered its textures on the wrong faces (reproduced and verified fixed in play mode).
**How to apply:** any new per-surface native deformation component must push its state
immediately before its own `process_mesh` call. GridWarp still has the same latent issue.

## D-039 2026-11-06 — Skin sets are named JSON files in persistentDataPath/SkinSets
**Decision:** The Editor and Player share a library of named sets (`SkinSets/<name>.json`, `active.txt`
= current). Names are sanitised to letters/digits/space/-/_ (no path escapes). The controller's
Save/Load now target the active set. The old single `pmsdk_skinset_default.json` is no longer read.
**Why:** artists need several skin layouts per install and a way to pick one for show.
**How to apply:** Player switching re-spawns via `PMSDKSkinLoader.SpawnAll` with `OverrideJsonPath`.
Delete/rename of sets is not built (files can be removed in the folder).

## D-040 2026-11-06 — Output background colour is an app-level setting; Editor never autosaves on quit
**Decision:** `PMSDKSkinStore.BackgroundColor` (`background.txt`, RRGGBB) drives both the preview and
the output camera clear colour. The Workspace's save-on-quit is compiled out in the Unity Editor.
**Why:** a grey wall needs a matching background instead of black; and leaving Play mode in the
Editor raises OnApplicationQuit, which overwrote the saved set shared with the built EXE.
**Bug fixed with it:** `PMSDKSkin.Update` now re-caches while `content == null`; polygon/freeform
skins have no corner pin to trigger the old re-cache, so their video/image was never pushed (white).

## D-041 2026-11-06 — Photo -> skin extraction lives in the C++ SDK (SkinGen module)

**Decision:** New module `pmsdk::SkinGen` (`include/PMSDK/SkinGen/SkinGen.h`, C API
`PMSDK/C_API/SkinGenAPI.h`). Input: a photo, ideally a PNG with a transparent background (also
colour-key and GrabCut for ordinary photos, or a caller mask). Output per detected PART of the
object: pixel mask (cropped), simplified outline polygons with holes, bounding quad. Hosts build
either a "quad + mask" (corner pin) skin or a polygon skin from it. OpenCV use is allowed in SkinGen
as well as Calibration (it is already a pmsdk link dependency).
**Parts:** thick body vs thin appendage via morphological opening (width = `thinPartFraction` of the
object's short side), then touching small pieces merge (statue + trident -> 2 parts); analysis runs at
<= 640 px, final masks at full resolution with every pixel in exactly one part.
**Why:** one implementation for every engine binding; pixel-accurate silhouettes keep holes/thin
features that a 128-point polygon cannot. **Limits:** a photo only registers with the projector if taken
from the projector's viewpoint (or after camera->projector mapping); holes need the mask path.
**Verification note:** algorithm parameters were tuned and cross-checked in Python/OpenCV on the two
fixture PNGs (`tests/data`); the C++ build + gtest run is tracked in tasks.md.

## D-042 2026-11-16 — Unsupported videos: offer an FFmpeg conversion instead of failing silently

**Decision:** A video the player cannot decode raises `PMSDKSkinContent.VideoProblem`; a modal flow offers
to convert it to H.264 MP4 (HD <=1920 wide, or Light <=1280) next to the original (`name_pmsdk.mp4`,
never overwriting; fallback `persistentDataPath/Converted`). FFmpeg is found on PATH, in the registry
PATH (so a fresh install works without restarting), winget and app-local folders. If missing, the user
is asked before an installer runs: `winget install Gyan.FFmpeg`, else a download from gyan.dev that is
SHA-256 checked, copied to `%LOCALAPPDATA%\PMSDKfmpegin` and added to the USER PATH only (no admin).
**Why:** artists hit mkv/HEVC/ProRes files the platform decoder rejects; converting once is the fix.
**Safety:** both the conversion and the install need an explicit click; arguments are passed as a list
(no shell quoting/injection); the original file is never modified; Cancel kills the process tree.
**Caveat:** the installer downloads ~110 MB and trusts the checksum published by the same host; winget
(first choice) verifies its own manifest hash.

## D-043 2026-11-16 - Photo skins in Unity: mask on the quad (primary), background-coloured hole skins (fallback)

**Decision:** A photo part becomes a corner-pin Rectangle skin whose silhouette comes from a grayscale PNG
mask (`SkinMasks/<skinId>.png`, bare file name in `mask.maskFile`) sampled in `PMSDK/UnlitWarp` (`_AlphaMask`,
bilinear, discard below ~0.004). Alternative modes: polygon (<=128 pts) with each hole as a separate polygon
skin using content mode `Background` (the output background colour) at a higher z-order, or outline only.
**Why:** the mask keeps holes and thin features exactly and reuses corner-pin registration; hole skins are
the usual mapping-tool fallback (stacked mask shapes) when only polygons are available.
**Deployment note:** the new DLL links OpenCV dynamically: ship `ProjectionMappingSDK.dll` with the opencv_*/image DLLs.

## D-044 2026-11-16 - Auto Adjust Phase 1: camera verify-and-refine of one planar skin (OAK-D, checker, correction grid)

**Answers to the plan's open decisions (O1-O5):** O1 viewer-perspective - "correct" means the content seen from
the camera is one exact perspective image of the unit square; by default that homography is the least-squares
fit to the detected corners, so the skin stays where the user put it and only its inside is straightened
("keep corners, fix interior"; an explicit camera-space target quad is supported in the C++/C API for later).
O2 OAK-D only (no RGB webcam available). O3 the PNG is a design image run through SkinGen (Phase 2 concern).
O4 manual corner handles. O5 success = RMS <= 3 px and max <= 8 px at camera resolution within <= 4 corrections.

**Decisions:**
1. **Measurement = projected checkerboard, not Gray code.** A 10 x 7 checker (white margin; squaresX+squaresY odd
   so a 180-degree view is told apart by colour; mirrored orderings rejected by handedness) is found with OpenCV
   `findChessboardCornersSB`; when the whole board is not visible, each corner is refined around the previous
   detection and kept only if it shows the checker's saddle pattern (partial occlusion). The camera -> projector
   relation needed for the update comes from the corners themselves (their projector positions are known from
   the current warp), so no Gray-code pass is needed in the loop. Gray code stays for coarse placement (Phase 0/2).
2. **Correction = per-skin offset grid after the corner pin** (`PMSDKSkin.SetCorrection`, 9 x 9 default, bilinear in
   content UV, raster units), fitted by regularised least squares (second-difference smoothness, pinned corner
   nodes), damped (0.8) and step-limited. Applied in C# by `PMSDKMeshWarp` through `IPMSDKWarpOffsetSource` after
   the native warp; persisted as `correction {columns, rows, offsets}` in the skin-set JSON (old files: none).
3. **Quad skins use a 16 x 16 subdivided mesh** instead of 4 vertices (user-approved). A 4-vertex quad is
   interpolated per triangle and shears along the diagonal on a keystoned skin (the artefact D-022 meant to
   remove); the subdivided mesh follows the homography and gives the correction grid vertices to move.
4. **OAK-D frames come from a separate optional plugin `PMSDKOakCamera.dll`** (target `pmsdk_oakcam`, CMake option
   `PMSDK_OAKCAM_BUILD`, OFF by default) linked to the prebuilt depthai-core v2.32.0 (same version HoloTrack ships;
   all 37 imported symbols verified present in HoloTrack's copy) and deployed next to it in `Plugins/HoloTrack`.
   `ProjectionMappingSDK.dll` stays camera-free. The OAK is not UVC (D-034). The plugin uses the dynamic CRT
   (`/MD`) because depthai's C++ API passes STL objects across the DLL boundary. Lens distortion is removed with
   the OAK's factory intrinsics before scoring.
5. **Loop policy** (`PMSDKAutoAdjust`): measure -> correct up to 4 times -> final measure; stop early below 0.5 px;
   keep the best state seen; on abort restore the previous correction. The checker is shown through
   `PMSDKSkin.TestPatternOverride` (content untouched), the photo mask is lifted and other skins hidden while
   measuring, all restored afterwards. Rectangle skins only in Phase 1. The Workspace records one undo step and saves.

## D-045 2026-11-16 - Auto Adjust Phase 2: facets from a white/black flood, corner snap, shape-adapted checker

**Decisions:**
1. **Facets come from the projector's own light.** With every skin hidden, the projector background is flooded
   black then white (all cameras rendering the skin layer, restored afterwards). Facets of a folded surface
   differ in brightness, so the lit area (white - black > 25) is split where the blurred log-brightness
   changes faster than 0.035 per pixel; the border band is then regrown into the neighbouring regions.
   (Thinned Canny edges were tried first and rejected: they leave gaps where an inner fold meets the outline,
   so regions leaked into each other.) Each facet gets an outline and a fitted quad.
2. **Snap**: the facet holding most checker corners is the skin's facet; new corner-pin corners come from the
   camera -> projector homography fitted to the checker corners (exact for a flat facet), the correction grid
   is cleared, and refinement continues against the facet quad (corners not pinned). Opt-in toggle.
3. **Checker adapts to the skin shape** (~5 squares across the short side, proportionally more along the long
   side, sum odd): long thin facets made the fixed 10 x 7 board's squares too elongated to detect.
4. **Ellipse and photo-mask skins** are measured with masks suppressed at runtime (`PMSDKSkin.SuppressMasks`),
   not by editing their data. **Rectangle edge feather** for seams is opt-in (Per-edge feather on a Rectangle,
   `_RectFeather` in `PMSDK/UnlitWarp`; Rectangles ignored it before).
5. **Surface-metric** is reported, not enforced: with a facet size (mm) the score is also given in mm
   (mean edge scale of the facet / content quad). Making squares the same physical size ACROSS facets is a
   content-layout problem (per-facet crop of a shared canvas) and is not implemented.
6. "Adjust all" runs skins one after another in one camera session (OAK start takes ~2 s).

## D-046 2026-11-16 - Auto Adjust Phase 3: per-skin warp map (raster -> content UV) for curved surfaces

**Decision:** Gray code (robust, with inverses) is projected in the skin's CONTENT space through its current
warp, so decoding gives camera pixel -> content UV directly. "Correct" stays viewer-perspective (D-044): the
target UV of a camera pixel is the best-fit perspective (normalised homography) camera -> UV. Each sample's
projector position comes from the skin's warp (batch native evaluation), samples are splatted onto a map over
the skin's raster bounds and holes are filled by pull-push, limited to 12 map pixels from data. The map file
(`<skinId>_warp.pmwm`, small binary format, `PMSDKWarpMapFile`) lives next to the photo masks; the shader samples
it at the raster position (UV1) and uses the result as the content UV (RG premultiplied by validity so bilinear
filtering never mixes in invalid texels). Masks keep using the mesh UV. **Why a map, not a finer grid:** it
follows any smooth shape at map resolution and costs one texture fetch. **Lifecycle:** the map is built last;
running Auto Adjust (which changes geometry) switches it off and says so.

## D-047 2026-11-16 - Auto Adjust Phase 4: surfaces from OAK-D depth, placed with a full-raster Gray-code map

**Decisions:**
1. `PMSDKOakCamera.dll` optionally streams stereo depth aligned to the colour camera at the colour output size
   (StereoDepth DEFAULT preset, LR check, subpixel; per-pixel median of 5 frames in C#), so depth pixels share
   the colour intrinsics and the Gray-code camera pixels.
2. Planes: sequential RANSAC on the back-projected cloud (every 4th pixel), least-squares refit, and only the
   largest image-connected piece per plane (parallel facets elsewhere become separate surfaces). Pixel rays are
   undistorted with the lens model first: on the wide OAK lens, ignoring distortion bends a flat wall (tested).
3. Placement: a temporary full-raster skin shows Gray code, giving a dense camera -> projector map; per plane,
   the decoded pixels inside its outline give an exact camera -> raster homography (after undistortion), which
   maps the plane's quad to the new skin's corners. Planes not lit by the projector, seen at > 75 degrees, or
   mapping far outside the image are skipped with a reason. Measured plane size becomes the skin's facet size.
4. Click-to-segment and PNG-to-scene feature matching stay out (the user wants to study them first).
**Unverified:** whether OAK's aligned depth is in the raw (distorted) colour geometry, as assumed here.

## D-048 2026-11-16 - Auto Adjust: measure the skin border, keep-corners target from the observed corners

**Problem (found in the sim walkthrough):** the checker's inner corners stop one margin plus one square short
of the skin border (~18 % per side), so Phase 1 never measured that band; the grid there was only
extrapolated, and the score (checker corners only) could pass while the edges still bent. On the waved sim wall
the whole-skin error went 13.3 -> 16.5 px max while the checker score went 1.03 -> 0.18 px.
**Decisions:**
1. `PMSDKSkinEdgeProbe` (managed, no native change) reads the camera profile along the edge normal at evenly
   spaced points on each border (one per checker square along that edge), takes the outermost strong
   bright-to-dark step (white margin -> dark outside) to sub-pixel precision, undistorts it, and drops samples
   that disagree with every line through two of their nearest neighbours on the same edge.
2. Only the distance across the edge is observable, so a border sample is scored as the ideal point moved by
   that normal distance alone (`AcrossOnly`). Border points join the checker corners in Measure/Refine; the
   score and status now count both ("N corners, M border points").
3. The target is fixed before the border points join, as an explicit quad: the facet quad after a snap;
   with pinned corners ("keep corners", O4) the skin's observed corners, where lines through the two border
   points nearest each corner meet, so the edges become straight between corners that do not move; otherwise
   (or if a corner cannot be found) the best fit to the checker corners. Previously the target was the checker
   best fit, which conflicts with pinned corners as soon as the border is measured.
4. Rectangle skins only (Ellipse borders are not straight); `PMSDKAutoAdjust.MeasureSkinEdges` (default on)
   switches it off. `MeasureSkin` (warp-map verification) still scores checker corners only.
**Sim result:** worst point off the straight quad through the corners 13.0 -> 4.8 px, whole-skin best fit max
13.3 -> 3.3 px, checker interior 0.24 px RMS. **Unverified on hardware:** real margin contrast and how close the
OAK sees the border to other lit surfaces.


## D-049 2026-11-17 - Map a surface marked in the camera image (hook for the AI cutout)

**Context (first hardware run, OAK-D + soffit):** the user wants to choose the surface on a camera photo; today
by hand (red outline on the raw OAK frame), later by an AI cutout of the object. The marked soffit band spans
several facets, so a plane fit (Find surfaces) or a plain corner-pinned quad cannot describe it.
**Decisions:**
1. Input is a camera-space mask (raw OAK size, row 0 = top, > 127 = surface). This is the single hook: a
   hand-drawn mark and an AI cutout produce the same thing, nothing downstream changes.
2. `PMSDKSurfaceFinder.MapMarkedSurface` projects Gray code through a temporary full-raster skin (same probe as
   Find surfaces), keeps the decoded samples inside the mask, and creates ONE Rectangle skin = raster bounding
   box of those samples, cut to their raster footprint by an alpha mask (mesh UV is a plain rescale of raster
   position). Folds need no model. Gray-code bit errors (~0.1 % of samples on hardware) land as isolated specks:
   the footprint's small islands (< 2 % of the largest, found on the raw splat before gap closing) are dropped.
3. `PMSDKWarpMapBuilder.SetCameraRegion` restricts the warp map to the same camera mask. Without it a reflection
   of the surface (the glass doors under the soffit) decodes to the same projector positions from other camera
   pixels and the map turns to speckle.
4. Probe skins use `ZOrder` = one above every skin. The old 100000 put the probe 50 units in front of the
   projector camera, outside its clip range, so Find surfaces / mapping projected nothing on hardware (the sim
   ignores depth, so tests never saw it).
**Hardware facts (2026-11-17):** auto exposure swings between the white and black frames (means 116 vs 211) and
breaks decoding; with exposure locked (3000 us, ISO 400) inside the mark white 243 / black 73. With that,
117,598 of 117,664 marked pixels decoded, 99 strays dropped, skin made in 13.8 s; warp map from 29,390 samples
in 12.3 s; the grid then reads straight and evenly spaced across the fold from the camera. The default settle (3
Unity frames + 3 camera frames) was enough at 15 fps.

## D-050 2026-11-17 - Workspace: locked exposure, marked-surface buttons, camera region kept per skin

**Context:** hardware run 1 (D-049) was driven from code; the user asked for buttons and a default exposure lock.
**Decisions:**
1. The Auto Adjust panel creates every OAK camera with a locked exposure: field "Exposure ms (0 = auto)",
   default 3 ms at ISO 400 (`PMSDKAutoAdjustPanel.DefaultExposureMs`), the value that worked on the soffit. No
   native change (the plugin already had `pmoak_set_manual_exposure`); locking the auto value in place would
   need a DLL rebuild and stays a follow-up.
2. File hand-off, no in-app drawing: "Camera photo" saves the raw OAK frame to
   `persistentDataPath/CameraMarks/camera.png` and opens the folder; the user (or an AI cutout) saves
   `camera_marked.png` next to it; "Map marked surface" reads it (`PMSDKCameraMark`). Accepted: a copy of the
   photo outlined or filled in pure red (filled at the file's own resolution so a thin outline stays closed), or
   a black-and-white mask (white = surface, the AI format). Same size as the photo or a whole-number upscale.
3. The camera region is kept per skin by name, `<skinId>_camera.png` in SkinMasks (no JSON schema change);
   "Build warp map" uses it automatically when present (`SetCameraRegion`), otherwise every lit pixel as before.
4. Warp-map default pattern stays 512: with the camera region it gave a clean map on hardware (the earlier 512
   speckle was the glass reflection).

## D-051 2026-11-17 - Physical grid spacing: surface-aware validation and a physical-spacing warp-map target

**Question (user, with photo `HardwareTest~/result_grid_warpmap.png`):** cells look stretched / compressed between POP
facets and some lines look bent; find the root cause and make the grid physically uniform on each facet.
**Findings (code + hardware):**
1. No UV-island layer exists: a skin is a 2D projector-raster quad whose mesh UV is the unit square (16 x 16
   subdivided). UV layout / "Average Islands Scale" cannot be the cause.
2. Camera lens distortion is already removed before every fit (factory intrinsics, 14 coefficients). The reference
   photo is the RAW frame: undistorted (`HardwareTest~/result_grid_warpmap_undistorted.png`) its lines are straight
   across the fold. The visible bending was the lens.
3. Root cause of the physical non-uniformity: the warp-map target (D-046, decision O1 "viewer perspective") is ONE
   best-fit homography of the undistorted camera image over the whole skin, i.e. "looks flat from the camera". On a
   folded POP band that forces different physical cell sizes on differently oriented facets (sim: -35 % / +57 %).
   This is by design of O1, not a bug in the mesh, the projector warp or the camera model.
4. No projector intrinsics/extrinsics exist; projector geometry is measured densely by Gray code instead, which
   already includes projector lens and keystone.
**Decisions:**
1. `PMSDKSurfaceGeometry`: facets from depth planes, every camera pixel assigned (outline, then measured depth near
   folds), facets unfolded about their fold lines into one mm frame (distances along the surface).
2. `PMSDKSurfaceMetrics` + `PMSDKSurfaceReport`: a physically correct projection maps content UV to the unfolded
   surface by one affine map; per facet spacing error (%), cell size, max cell-dimension error, straightness (mm),
   shear, fold transitions (jump mm, spacing change %), overall RMS / P95 / max after decode-outlier rejection,
   PASS / FAIL against `PMSDKSurfaceTolerance` (default RMS 3 mm, P95 6 mm, facet spacing 2 %, shear 1 deg, fold
   jump 5 mm). Camera pixels never enter the error terms.
3. `PMSDKWarpMapTarget.PhysicalSpacing` in `PMSDKWarpMapBuilder` (camera perspective stays the default): target UV =
   unfolded mm (trimmed extent, optional `ContentAspect`), then measured through the map and corrected in closed loop
   (`RefinePasses`, a pass is kept only if RMS drops >= 5 %). Both targets now drop isolated Gray-code decode errors
   (a sample must agree with 2 camera neighbours).
4. Diagnostics: `PMSDKCalibrationGrid` (labelled "column.row" grid), `PMSDKSurfaceDiagnostics` PNG (facet tint,
   expected vs measured intersections, error vectors), reports in `persistentDataPath/SurfaceReports`.
5. Panel: "Physical spacing (depth)" toggle, "Content aspect", "Show calibration grid", "Measure on surface (depth)".
6. `PMSDKSurfaceGeometry` refuses when < 60 % of the surface region lies on measured facets, instead of flattening
   the surface onto wrong planes.
**Hardware result (2026-11-17, OAK-D Pro W, soffit 1.6-2.9 m away):** depth is 85-97 % valid but cannot resolve the
facets: inside the marked band RANSAC finds parallel slabs with one normal (~60 deg view angle, 13-17 mm RMS),
16 px patch noise 9-15 mm, projected random dots do not help; the native detector finds 0-1 planes. The physical
target therefore cannot be built from OAK stereo depth on this installation; the guard reports it. Simulation:
camera-perspective map RMS 326 mm FAIL -> physical-spacing map RMS 1.39 mm PASS; lens model required (no model: RMS
103 mm FAIL); closed loop converges in one pass. **Next:** metric projector-camera calibration + native
`pmsdk_decoder_decode_and_triangulate` (large baseline, mm-level geometry) as the geometry source for
`PMSDKSurfaceGeometry` - or the camera much closer / OAK IR dot projector (native change) for depth.

## D-052 2026-11-17 - Projector-camera self-calibration and triangulated depth for physical spacing

**Context:** D-051 needs facet geometry; OAK stereo cannot resolve the POP at ~2 m. With the OAK on top of the
projector (baseline ~1/25 of the distance) projector-camera triangulation was just as coarse (~100 mm per Gray step).
The user moved the OAK ~1 m to the right of the projector.
**Decisions:**
1. `PMSDKProjectorCalibration` (managed, no DLL change): camera intrinsics known; projector = pinhole, square pixels,
   cx = raster centre, unknown f and cy. Normalised 8-point fundamental matrix with RANSAC (Sampson, 2 px), self-
   calibration from the equal-singular-value constraint of Kp^T F Kc (grid + local refinement), pose from E
   (cheirality), midpoint triangulation, metric scale from the OAK depth median. Refuses single-plane scenes
   (homography explains >= 90 % of F inliers) and poor fits (median reprojection > 2.5 px). Output includes a
   triangulated depth image of everything the projector lights, saved in `persistentDataPath/ProjectorCalibration`.
2. `PMSDKSurfaceFinder.CalibrateProjector` (full-raster Gray code, 1024 cells) also rewrites the camera region of every
   marked skin from its projector-space quad + alpha mask (largest piece), so moving the camera needs no re-marking.
3. `PMSDKWarpMapBuilder.ProjectorCalibration`: when set (same camera size) its depth replaces OAK stereo for the
   physical-spacing target and measurements; depth outside the camera region is ignored for plane detection.
4. Panel: "Calibrate projector" + status line; the saved calibration is loaded at start. Valid only while camera and
   projector stay put.
5. Editor `Open On Primary` keeps the preview topmost (the chat window had covered a capture).
**Hardware (2026-11-17, OAK ~1 m right of the projector):** calibration f 901 px @1920 (throw ratio 0.47), cy 1.04 H,
baseline 913 mm, median reprojection 0.46 px, 77 % inliers; first camera position gave 885 px / 1.02 H independently.
Triangulated patch noise ~3.5 mm. The marked band is ONE plane (view angle ~38 deg); the zig-zag is its outline.
Measured on the surface: camera-perspective map RMS 154 mm, P95 311 mm, shear 13 deg -> physical-spacing map RMS
3.27 mm, P95 5.89 mm, shear 0.01 deg, straightness 3.0 mm RMS. Formally FAIL on RMS (limit 3 mm); the closed-loop pass
could not improve it (rolled back), consistent with the ~3 mm measurement noise floor. Limits were not changed.

**D-052 addendum (2026-11-17, repeatability):** the OAK was bumped after the first calibration (frames differ by
~119 px); recalibrated (f 905 px, cy 1.04 H, baseline 892 mm, 0.39 px - third estimate, all within 2 %), no drift
during the runs (0.05 px). Two measurements of the SAME physical-spacing map: noise 1.5 mm RMS per run (P95 3.6 mm);
systematic 7.5 mm RMS (P95 12.7 mm, max 29 mm), a smooth bowl rising toward the band ends
(`HardwareTest~/repeatability_systematic_error.png`). The earlier 3.27 mm was self-consistent (same calibration built
and measured the map), not a noise floor - that claim is withdrawn. The bowl matches unmodelled lens distortion
(projector modelled as a distortion-free pinhole; UST lenses distort toward the edges). Next: projector radial
distortion in the calibration (non-linear refinement) and an independent tape-measure check of cells on the POP.

## D-053 2026-11-17 - Measured 3D points instead of ideal planes; projector distortion not added

**Evidence:** (1) offline LM fit of projector radial distortion on the real correspondences: k1 0.008, k2 -0.003,
reprojection 0.31 -> 0.25 px, band flatness unchanged - distortion does not explain the 7.5 mm systematic error, so it
was NOT added (the user had asked for it on my earlier hypothesis). (2) The triangulated band deviates from its best
plane by +-5 mm (ridge along the inner corner and the lower edge, `HardwareTest~/band_flatness.png`); placing pixels where
their ray meets the IDEAL plane shifts them sideways by deviation x tan(view angle ~42 deg) = 4.5 mm RMS, 9 mm P95,
different per camera position - matching the measured systematic error.
**Decision:** `PMSDKSurfaceGeometry.TryBuild(..., useMeasuredPoints)`: with precise dense depth (projector triangulation)
each pixel uses its measured 3D point (depth box-filtered 9 px), flattened into its facet's unfolded frame; planes still
define facets and folds. Points > 20 mm off their facet's plane (side faces, smoothing across edges) are dropped.
`PMSDKWarpMapBuilder` enables it whenever the projector calibration supplies the depth. OAK stereo keeps ray-plane.
**Hardware (camera position B, verified still since calibration: 0.03 px):** old map (built at A with ideal planes)
measured with points: 8.27 mm RMS / 15 mm P95. Rebuilt with points: 3.14 mm RMS / 5.5 mm P95 / shear 0.01 deg /
straightness 2.85 mm - self-consistent (same calibration builds and measures); independent confirmation still open.

**D-053 addendum (2026-11-17, independent check):** OAK moved 30 cm further right (position C; the band's left end is
near the image edge, seen at a grazing angle). Calibration C: f 900 px, cy 1.05 H, baseline 1089 mm, 0.41 px (4th
estimate, all within 2 %). The map built at B (3.14 mm self-measured) measured from C: 8.48 mm RMS / 14.3 mm P95 on
the full region (largest vectors at the band's lower fold edge), 6.68 mm RMS / 11.7 mm P95 with the region eroded by
15 px. Cell size B 205.8 x 115.1 mm vs C 199.0 x 111.5 mm (3 % scale difference from the OAK-depth scale). The
self-consistent 3.14 mm is NOT confirmed; two calibrations disagree by ~7 mm inside the band. Which one is closer to
reality needs ground truth (tape measure). Candidates: calibration drift between positions (self-calibration has no
redundancy beyond 2 unknowns), camera lens model at the image edge, depth-median scale.

**D-053 addendum (2026-11-17, phone photo, calibration-independent):** user photo from a third viewpoint
(`HardwareTest~/Media (4).jfif`, analysis `phone_photo_check.py`). Grid lines straight to 1.7 px median / 3.8 px P95
(~line width). Cross-ratio of 4 consecutive lines (= 4/3 for equal spacing in any perspective): along the band 63
quadruples, median spacing error -0.03 cell (~6 mm of a ~200 mm cell), no trend from end to end; across the band
inconclusive (rows 8-15 px tall in the photo, label boxes interfere). Consistent with the 3-8 mm camera measurements
and with the user's visual judgement; absolute scale and vertical spacing still want a tape check.

## D-054 2026-11-17 - Leave off-surface areas dark in physical-spacing warp maps; user guide

**Problem:** the marked skin's footprint included a thin side face below the band's lower fold. Its pixels were
rejected as off-surface, but the warp map's gap filling still spread content there (ragged grid fragments).
**Decision:** `PMSDKWarpMapBuilder.BlankOffSurface` marks map texels invalid where off-surface samples outnumber surface
samples (after the first build and after every correction pass; `MapSamples.OffSurfaceRaster`), so the shader leaves
them dark. The off-surface tolerance is 15 mm (~3x the band's noise + relief) instead of 20 mm. The skin outline
itself is unchanged. Hardware (position C): rebuilt band map 3.07 mm RMS / 5.7 mm P95 self-measured; side face dark
(`HardwareTest~/edge_fix_before_after.png`). User guide: `docs/auto-adjust-user-guide.md`.

## D-055 2026-11-17 - One-click "Calibrate skins" for hand-drawn skins (Polygon included)

**User requirement:** draw skins by hand (Rectangle or Polygon), press one button, and the camera makes the content
equal-sized on the surface - no new skins, no photo marking. Hardware run showed: warp maps refused Polygon skins
(buttons greyed), Find surfaces / Map marked surface created unexpected skins, and a leftover "Surface probe" was saved.
**Decisions:**
1. Warp maps on Polygon / Freeform skins: the polygon mesh carries its raster position in UV1
   (`PMSDKSkinMeshBuilder.BuildPolygonMesh`), `PMSDKSkin` enables `_WarpMap` for them, and
   `PMSDKWarpMapBuilder.ContentToRaster` maps content UV (= outline bounding box) to raster.
2. No marked region needed: without a region file the camera region is the largest connected piece of the pixels the
   skin itself lit during its capture (kept for that run only).
3. Moved-rig detection: `PMSDKProjectorCalibration.MedianEpipolarErrorPx` of the skin's correspondences against the
   stored calibration; > 3 px -> `PMSDKWarpMapResult.CalibrationStale`.
4. Panel: **Calibrate all skins** / **Calibrate selected skin** run: projector calibration if none, then a physical-spacing
   warp map per skin; on a stale calibration it recalibrates once and retries. Other tools are listed under "Advanced".
5. The temporary probe skin (`PMSDKSurfaceFinder.ProbeId`) is skipped when a set is captured, applied or loaded.
**Verification (simulation only, hardware tomorrow):** polygon physical map through the real build path (synthetic
camera + depth, no region): 5.0 mm RMS / shear 0.1 deg (<1 camera px at 7 mm/px); polygon map on exact geometry: PASS;
stale detection: < 1 px still, > 3 px bumped; probe never captured. The panel button wiring itself is not exercised in
simulation (the synthetic camera is not 3D-consistent, so projector calibration cannot run there); every step it calls
is tested.

## D-056 2026-11-18 - Despeckled warp maps and spike-robust measured depth

**Hardware finding:** first "Calibrate all skins" run on the user's Polygon skin over the POP: the button chain worked,
but the projected content showed coloured specks and black dots. The saved map (`051066dd_warp.pmwm`) had isolated
texels 0.1-0.2 UV (2-3 grid cells) off their neighbours and 1-2-texel holes inside the surface; the build report was
FAIL (211 mm RMS, driven by those outliers). The triangulated depth is ~1 mm on the faces, with 1-2 % spike pixels and
bad values along edges.
**Decisions:**
1. `PMSDKWarpMapBuilder.DespeckleMap` runs after `BlankOffSurface` on every built / corrected map: a valid texel more
   than 0.02 UV from the median of its valid 8-neighbours (>= 5) takes that median; an invalid texel with >= 6 valid
   neighbours is filled; up to 4 passes (clusters). Outlines and blanked side faces (>= 2 texels wide) are kept.
   On the real map: 5316 -> 119 rough texels.
2. `BlankOffSurface` blanks a texel only when off-surface samples also dominate its 3x3 neighbourhood (no lone dots).
3. `PMSDKSurfaceGeometry.SmoothDepth` replaces pixels > 30 mm from their 3x3 median by that median before the 9 px box
   mean (replace, not drop, so the window stays symmetric on steep surfaces). Sim: 2 % spikes of 300-1500 mm move
   points < 2 mm and drop < 0.5 %; on the real depth the gain is small (the depth there was mostly clean).
**Not verified:** a new hardware build with these changes; the source of the wrong samples is not proven (decode errors
through the content or edge depth) - the despeckle treats the symptom generically.

## D-057 2026-11-18 - Reuse the projector lens when only the camera moved

**Hardware finding:** after the camera was moved, "Calibrate all skins" recalibrated the projector and self-calibration
returned a degenerate lens (focal 249 px, lens centre 0.40 H, baseline 2.26 m; earlier runs: ~900-923 px, ~1.02-1.05 H,
~1.1-1.2 m). The map then evened out cells in a distorted space (report self-consistent at 4.5 mm, but cells 335 x 130 mm
and visibly stretched squares).
**Decisions:**
1. `PMSDKProjectorCalibration.TrySolve(..., previous, ...)`: a plausible earlier lens (focal, principal y) is reused and
   only the pose is solved (`LensReused`); self-calibration runs only without one or when it no longer fits (median
   reprojection > 2.5 px, e.g. zoom changed). `PMSDKSurfaceFinder.CalibrateProjector` loads the saved calibration as
   `previous` before overwriting it.
2. `IsPlausibleLens`: throw ratio 0.3-4, lens centre y -0.5..1.5 H; an implausible self-calibrated lens is refused with
   an error instead of being saved.
**Note:** the calibration saved at 10:35 has the degenerate lens, so it is not reused; the next calibration
self-calibrates again (and now fails loudly if it is degenerate).

## D-058 2026-11-18 - Fixed projector lens and a simplified inspector

**Hardware finding:** after D-057, recalibrating from the moved camera self-calibrated again and found another wrong
lens (focal 674 px, centre y 0.68 H vs ~900-923 px / ~1.02-1.05 H); the map had 688 x 309 mm "cells" and large blanked
(black) areas. Self-calibration of the lens is not reliable from every camera position; the lens never changes.
**Decisions:**
1. The projector lens can be fixed: `PMSDKProjectorCalibration.SaveLens / TryLoadLens / ClearLens`
   (`ProjectorCalibration/lens.json`). When set, `CalibrateProjector` solves only the camera pose
   (`TrySolve(..., lockLens: true)`) and fails with a message when the lens does not fit - no silent self-calibration.
2. The inspector shows only Calibrate all / selected skin, Calibrate projector, Clear selected skin, Show calibration
   grid and the status lines; exposure, projector lens, content aspect, Build warp map, Measure, Physical spacing, the
   older checker tools and the skin-creating tools are under "Show advanced settings".
3. The calibration distance is an output, never an input: the tape distance is only a check of the reported baseline.
**Verification:** simulation (fixed lens used / wrong fixed lens refused / lens file round trip). Office lens values
(923 / 1103) come from the 10:22 calibration and agree with the four earlier ones within ~3 %; not yet confirmed from
the new camera position on hardware.

## D-059 2026-11-18 - Projector lens learned from all camera positions; enclosed map holes filled; probe listing fix

**Hardware finding:** single-position self-calibration gave 249, 674 and 884 px for the same lens from three camera
positions. After two recalibrations (884 px, centre 1.10 H) the cells were equal-sized again, but black patches stayed
inside the skin (enclosed holes where samples near folds were judged off-surface) and the temporary probe skin stayed
in the skin list ("2/2: Surface probe").
**Decisions:**
1. Each projector calibration stores what it measured about the lens (fundamental matrix + camera K) in
   `ProjectorCalibration/lens_history.json` (newest 12). The lens is solved from the current and all stored positions
   together (sum of essential-matrix costs), inside the plausible range; a calibration saved before the history
   seeds it through its pose (`ObservationFromPose`). Order: fixed lens (Advanced) > learned lens > previous lens >
   error. "Forget projector lens (zoom changed)" clears the fixed lens and the history.
2. `PMSDKWarpMapBuilder.FillEnclosedHoles` after the despeckle: invalid texels not connected to the map border are
   filled inward from their valid neighbours; edge-connected blanks (side faces, outside) stay dark. Real map: 353
   texels filled.
3. `PMSDKSurfaceFinder.RemoveProbe` deactivates the probe before Destroy, so the skin-list refresh in the same frame
   no longer lists or selects it.
**Limits:** an enclosed side face inside a skin would now be filled with content; the outermost margin (no camera
samples, extrapolated) can still look wavy. Joint lens estimation verified in simulation only.

## D-060 2026-12-17 - PMTrack module skeleton

**Context:** PMArtGen needs a native tabletop perception module (OAK camera to tracked objects). It must not disturb the
existing SDK, HoloTrack or oakcam builds, and C# (Unity) will P/Invoke it, so the ABI needs to be stable from day one.
**Decision:**
1. New module `pmtrack/` (target `pmtrack`, output `PMTrackSDK`) enabled by `PMTRACK_BUILD` (default OFF), modelled on
   `holotrack/` (D-029): independent DLL, no link to `pmsdk`, public headers under `include/PMTrack/` (shared include root,
   not `pmtrack/include/` as the PMArtGen plan sketch shows, to match HoloTrack), own `PMTRACK_API` export macro.
2. C API `pmt_*` per PMArtGen plan section 3.6 (status enum, POD structs with fixed arrays and fixed-width types,
   opaque handle, thread-local last error, no exceptions across the boundary). Only version/error/config/create/destroy
   work; start/stop return `PMT_ERROR_DEVICE` until the device card lands.
3. The skeleton depends on the standard library only (gtest for tests); DepthAI/OpenCV are added by later cards.
4. ABI struct layouts (`pmt_object_t` 88 B, `pmt_stats_t` 40 B, `pmt_config_t` 848 B) are pinned by tests.
5. CI configures the existing matrix with `-DPMTRACK_BUILD=ON` and runs `pmtrack_tests` through `ctest`.
**Consequences:** later cards fill the stubs without ABI churn; any layout change must update `LayoutTests.cpp` and the
C# binding together. PMTrack version (0.1.0) is independent of the SDK version. CI result is unverified until pushed.

## D-061 2026-12-18 - PMTrack core: own lens model, logging without linking pmsdk, split static core

**Context:** M1-08/M2-02/M2-08/M2-12 add the first real PMTrack pieces on top of the skeleton (D-060), which must stay an
independent DLL with no link to `pmsdk` and no OpenCV/DepthAI yet.
**Decision:**
1. **Own lens model instead of OpenCV in the core.** `pmt::Lens` (header-only) implements pinhole, OpenCV 5-coefficient
   and 14-coefficient rational distortion (tilt terms rejected) with a damped-Newton undistort, verified by round-trip
   tests on the rig's coefficients. OpenCV would pull a large dependency and a second toolchain surface into the
   perception DLL for ~100 lines of math; it can be added later if image warping needs it.
2. **Logging reuses the SDK vocabulary, not its Logger.** `PMSDK/Core/Log.h`'s `Logger` is exported from pmsdk, which
   PMTrack must not link (D-060). PMTrack uses the header-only `pmsdk::LogLevel` and `pmsdk::LogCallback` types with its
   own facade `pmt::log` plus a rotating daily file sink (opt-in, 7 days, default dir `logs/`).
3. **Static `pmtrack_core` + thin exported DLL.** All C++ logic lives in a static library so tests and the
   `pmtrack_catalog_check` tool can use C++ types directly without exporting them; only the C API is exported (hidden
   visibility is kept).
4. **ABI additions only.** New functions/structs (`pmt_stats_ex_t`, `pmt_image_t`, copy_debug_image, reload_rig, log
   functions); existing struct layouts are unchanged. `start`/`stop` semantics changed from "always DEVICE" to
   idempotent start/stop with a synthetic source (`replayPath` `"synthetic:"`).
5. **Rig strictness.** Required fields per `rig.schema.json` are enforced and transforms must be rigid; unknown extra
   keys are tolerated (forward compatibility). The primary camera is CAM_B (glyph/depth camera), else CAM_A.
**Consequences:** the C# binding must add the new functions in the same release; the readability map is computed from the
camera model and must be re-calibrated with the measured S1 data later (plan C5).

## D-062 2026-12-18 - Table calibration C1-C4 for PMArtGen (table frame, projector pose, validation, rig export)

**Context:** PMArtGen (top-down projector + camera over a pool table) needs the projector and camera in a common table
frame, to about 2 mm. The existing projector calibration (D-052..D-059) works in the camera frame with a self-calibrated
or fixed lens and a depth-median scale (~3 % off on hardware, D-053). Plan: PMArtGen `docs/02_Implementation_Plan.md` 3.4.
**Decisions:**
1. New code under `Runtime/Calibration/Table/`, double precision (`PMSDKRigMath.cs`: `PMSDKRigPose`, `PMSDKPinhole`,
   Horn absolute orientation, Jacobi eigen). The float-based existing classes are untouched.
2. Conventions: `T_a_b` maps FROM a INTO b (`p_b = T_a_b * p_a`), row-major 4x4, mm. Table frame T: origin at the play
   surface centre, +X to the A end, +Y across, +Z up (right-handed). Camera and projector frames OpenCV (+X right, +Y down,
   +Z forward), pixels top-left. The SDK raster (0..1, y UP) is converted in exactly one place
   (`PMSDKPinhole.RasterToPixel / PixelToRaster`, v = (1 - ry) H); a pose built with the y flip missing is caught by C3.
   Pixel centres: camera pixel index = coordinate (OpenCV), projector (p + 0.5), as in the existing calibration.
3. C1 `PMSDKTableFrame`: RANSAC plane (depth or triangulated points) for the normal; marker rays on the plane; METRIC SCALE =
   ratio of operator-measured to camera-derived marker distances (never the depth median); Horn fit of the markers gives
   `T_cam_table`. A mirrored marker list (camera below the table) is refused. A depth-free PnP-from-markers path exists as
   cross-check/fallback. Marker detection is a hook (`IPMSDKMarkerDetector`): the native core has no ArUco.
4. C2 `PMSDKTablePose` + `PMSDKPlanarPose`: camera ray x table plane -> planar 3D points <-> projector pixels; RANSAC over
   normalised-DLT homography poses (decomposed with K), then analytic-Jacobian Levenberg-Marquardt with the lens FIXED. The
   fine Gray-code bits can be skipped (`BuildCorrespondences`: contrast gate, cell centre). Reprojection RMS is reported as 2D
   RMS (`ReprojRmsPx`, used in the rig JSON) and per axis (`/ sqrt 2`).
5. C3 `PMSDKTableValidation`: 5 x 3 grid (100 mm margin) plus optional step points at their height (landing is intersected with
   the plane Z = target Z). Report: median / max, PASS iff nothing missing, median <= 2 mm, max <= 3 mm; JSON + PNG.
6. C4 `PMSDKRigProfile` / `PMSDKRigProfileExport`: `rig_calibration.json`, schema `pmartgen.rig/1`, own minimal JSON
   (`PMSDKJson`, round-trip double format) because JsonUtility cannot do nested arrays and the package has no JSON
   dependency. Reload reproduces matrices bit for bit. Tests validate against a copy of `rig.schema.json`
   (`Tests/Editor/TestData`) with a small schema checker.
**Verified:** synthetic rig mirroring `sim-pooltable-8ft` (27 EditMode tests, `PMSDKTableCalibrationTests`).
**NOT verified:** everything on hardware: real depth, ArUco centres, Gray-code decode quality, native undistortion of the
OAK rational-14 model (`PMSDKTableCalibration.TryUndistort` wraps the existing native call; untested here), crosshair detection.
**Numbering:** renumbered from D-061 to D-062 (2026-12-18): D-060 = PMTrack skeleton, D-061 = PMTrack core (branch feat/pmtrack-core).

## D-063 2026-12-18 - PMTrack links OpenCV (core, imgproc) and zlib into pmtrack_core

**Context:** the depth channel needs morphology, connected components, convex hull / minimum-area rectangle and a distance
transform on a ~560x275 grid every frame; session payloads are zlib streams. D-061 kept OpenCV out of the core only
because the lens model (~100 lines) did not justify it.
**Decision:** `pmtrack_core` links `opencv_core` + `opencv_imgproc` (vcpkg `opencv4`, already a dependency of pmsdk, static)
and `ZLIB::ZLIB` (pulled in transitively by opencv4, no `vcpkg.json` change). `pmt::Lens` stays our own header-only code (D-061)
and is used for all projection; OpenCV is used on the grid only. Public headers do not include OpenCV (pimpl in
`DepthChannel`). The optional `pmtrack_replay` tool additionally links `opencv_imgcodecs` for PNG dumps. No DepthAI.
**Consequences:** `PMTrackSDK` grows by the static OpenCV parts it uses; the OpenCV version is the SDK's vcpkg baseline.
The mold matcher (M4: NCC + ICP) can use the same dependency.

## D-064 2026-12-18 - Session replay and recording semantics

**Context:** cards M2-03 (replay/recorder). The lab recorder (PMArtGen `tools/m0_session.py`, format v1) is the reference.
**Decision:**
1. The reader is the format spec, not a Python port: CSV rows past the end of the `.bin` or truncated are dropped, a CRC
   mismatch is reported (never aborts), unknown index keys are ignored, `raw_len` must equal the stream's frame size.
2. `replayPath` = session folder (optionally `?fast,speed=N,loop`); `synthetic:` is unchanged. Depth is the master stream;
   IR (`mono`) is attached by equal `seq`; colour is ignored by the tracker. `Frame::seq` is the 1-based emission counter,
   `deviceTimestampUs` is relative to the first emitted frame.
3. **Fast replay is lossless and deterministic:** the ring blocks the producer (`IFrameSource::Lossless()`); timed
   replay keeps the live drop-oldest behaviour. `pmt_stats_t::deviceState` gains the value 2 = "source ended and all
   frames processed" (additive; no layout change).
4. `pmt_record_start/stop` record what the pipeline sees (depth + IR, streams `depth` and `mono`, zlib level 1) on a worker
   thread; a full queue (24 slots) drops frames from the recording only. Recorded sessions replay and verify with the
   lab tools. Colour is not recorded by PMTrack (it does not receive colour yet).
**Consequences:** `pmt_record_*` and `deviceState == 2` must be mirrored in the C# binding. Sessions recorded by PMTrack
carry only the rig profile's intrinsics in `calibration` (no factory `raw_eeprom`).

## D-065 2026-12-18 - Depth path geometry approximation, pose estimator, placeholder tracker

**Context:** the OAK depth stream is in the rectified, undistorted CAM_B geometry and its rectified intrinsics are not
recorded (session format 7, open point); the rig profile holds CAM_B's raw intrinsics, distortion and `T_cam_table`.
**Decision:**
1. **Approximation:** pixel rays use the CAM_B lens model including distortion (`pmt::Lens::Undistort`). The error is largest
   at the image corners; it is covered by the empty-table flatness test (synthetic) and must be re-checked on the first
   real table recording. Fix path (later): derive the rectified intrinsics with `cv::stereoRectify` from the calibration, or
   rectify in PMTrack. Depth is treated as optical-axis distance.
2. **Pose estimator:** cell-mean height maps only decide *which* pixels belong to a blob. x, y, theta and the footprint size
   come from footprint-weighted moments of the individual top-surface depth samples (pixel footprint from the ray LUT
   Jacobian), excluding steep-step pixels. Reason: with 2-4 samples per 4 mm cell and an occlusion shadow beside every
   object, thresholded cell masks were biased 2-5 mm; the sample moments give <= 2 mm / 1 deg near the camera axis
   (<= 2.5 deg at the far table corners, noisy sparse samples). Side lengths read about 3-5 mm small; the book size check
   has an 8 mm tolerance.
3. **Arm rules** exactly as plan 3.5 step 4; arms never become objects and become convex-hull occlusion zones.
4. **Placeholder tracker:** `TrackAssigner` gives the snapshot stable ids and the lifecycle states until the real tracker
   (M2-07). It is deliberately simple and is replaced, not extended. `IObjectFitter` is the extension point for molds.
**Consequences:** absolute accuracy on the real rig also depends on the table calibration (C1) and the item above; the
synthetic accuracy figures only bound the algorithm.


## D-066 2026-12-18 - Card channel: ArUco detection, edge-fit pose, height-aware plane (M2-07)

**Context:** plan 3.5 asks for `aruco::ArucoDetector` with sub-pixel corners, undistorting the 4 corners only, a +-15 % size
check and catalogue mapping, <= 6 ms per frame, settled pose <= 1 mm / 0.5 deg. The synthetic harness (D-068) showed that the
detector's own corners are not good enough on this lens: the rational-14 distortion of CAM_B curves the glyph edges (about
3 mm/px at mid range), and `CORNER_REFINE_SUBPIX` is also very sensitive to its window (corner errors 0.3-1 px, i.e. up to
1.3 deg and 1.8 mm, systematic per position, not noise).
**Decision:**
1. **Detector:** OpenCV objdetect (already in the vcpkg opencv4 build, 4.12; `opencv_objdetect` added to `pmtrack_core`),
   dictionary taken from the catalogue (`aruco-4x4-50`, D-21 provisional; all glyph types must agree), `CORNER_REFINE_SUBPIX`,
   adaptive-threshold constant 12 (default 7 produced speckle contours on a cluttered image: 13 ms instead of 4 ms),
   perimeter limits in pixels (48..640, converted to OpenCV rates per image/ROI size).
2. **Pose from the edges, not the corners:** the detector corners only seed ~8 sub-pixel edge points per glyph side (half-level
   crossing of the border/quiet-zone step along the side normal); each point is undistorted individually (`PixelToTable`, no
   image remap; the edge points are still only a few dozen per card), lines are fitted ON the table plane (robust TLS, one
   outlier pass) and intersected. Straight table edges stay straight there, which removes the lens-curvature bias. Falls back
   to the detector corners if a fit fails. theta = least-squares rotation of the nominal square onto the 4 corners.
   This deviates from the literal "undistort the 4 corners only" of the plan; the cost is ~1 ms per 6 cards and it is the
   difference between 1.2 deg and 0.1 deg at mid range (`PMTrackCards.EdgeFitBeatsDetectorCorners`).
3. **Plane height:** the type's `heightMm` (0.5 mm); if the depth channel's height map under the card is >= 8 mm (a book) the pose
   is solved again on that plane (+0.5). Without it a card on a 30 mm book is off by 7 mm at 290 mm from the camera axis.
4. **Checks and mapping:** side length within +-15 % of `glyphSizeMm` (80 mm default), sides within 1.3x of each other, unknown
   ids counted and dropped, ids 46..49 never objects (returned separately), duplicates of one id in a frame keep the first.
5. **Schedule:** full frame every 2nd frame, other frames detect only in ROIs (bounding box grown by 20 px + 0.75 x size) around
   markers seen in the last 8 frames; a new card is therefore found at most one frame late.
**Measured (synthetic IR of the sim rig, noise 2, blur 0.6 px, 1 sample/position over the whole table):** centre (2.3-2.7 mm/px)
max 0.04 mm / 0.09 deg; mid (2.9-3.1 mm/px) 0.08 mm / 0.15 deg; edge (3.4-4.1 mm/px, 3-4 px glyph cells) 0.29 mm / 0.36 deg.
Time per 1280x800 frame, 6 cards: 4.4 ms full frame, 2.0 ms ROI frame; with strong projected content leaking into IR: 13 ms full
frame (known cost, treat it as a stress case). **These bound the algorithm only:** the renderer and the pose maths use the same
lens model, so calibration error (C1/C2) and real print/blur/lighting are not included.
**Consequences:** the real lens/blur may need `threshConstant`, `refineRelWin` and the window range retuned on the first S2
recordings; `CardConfig` exposes them. The corner markers 46..49 are available for the C6 drift check but nothing consumes them yet.

## D-067 2026-12-18 - TrackManager: association, One-Euro tuning, state machine (M2-09)

**Context:** replaces the placeholder `TrackAssigner` (D-065.4). Plan 3.5: nearest+type association with 60 mm / 30 deg gates,
One-Euro on x, y, unwrapped theta, states Appearing..Removed, Placed = variance < 1 mm / 0.5 deg over 300 ms, Occluded grace
1.5 s, settled jitter <= 0.3 mm with <= 1 frame lag.
**Decision:**
1. **Association** per class/type (cards also by instance), against the pose predicted from the filtered velocity, greedy by
   distance; books fold theta modulo 180. Channels are judged independently (depth-only or IR-only frames never make the other
   channel's tracks "missing"). Ids are never reused.
2. **One-Euro** (min cutoff 1 Hz, beta 0.1, derivative cutoff 3 Hz) with two additions: the derivative is taken against the
   previous RAW sample (unbiased velocity for vx/vy), and a speed DEADBAND (25 mm/s, 15 deg/s): the derivative of a noisy signal
   is never 0 and without the deadband it opened the cutoff (jitter 0.22 mm instead of 0.15 mm for 0.5 mm noise).
3. **PLACED is a resting mode:** a slow low-pass (cutoff x 0.3, no speed term) on the median of the last 3 raw poses; leaving it
   needs that median to move by 3 mm / 3 deg. Reason: with the plain filter one 3.9 deg outlier of a far-corner book (raw rms
   1.3 deg) opened the filter and moved the output 1.5 deg. On entering PLACED the filters restart at the mean of the
   300 ms window. Result: far-corner book angle error <= 0.9 deg filtered (raw worst 3.9 deg), position bias 1.3 mm (the depth
   estimator's, not filterable).
4. **States** as in plan 3.5 (details in architecture.md): stillness is counted from the first sighting, so a card put down at rest
   is PLACED 300 ms after it appeared; MOVING/SETTLING decided by pose change within 100 ms; OCCLUDED immediately when a zone
   covers the lost pose (the zone explains the miss), otherwise LIFTED after 3 uncovered missing frames (tolerates detector
   dropouts and the 1-2 frame delay between the IR card loss and the depth arm blob); LIFTED is held 300 ms, then REMOVED is
   reported in one snapshot and the track is deleted. A track lost before it left APPEARING is dropped silently.
   Return from OCCLUDED/LIFTED keeps the id: PLACED if the pose is within 3 mm / 2 deg, else SETTLING.
5. A card on a book is deliberately not fused with the book: two classes, two tracks (the card's pose is corrected for the book
   height in the card channel, D-066.3).
**Measured (synthetic harness, 30 fps):** card PLACED 300 ms after first sight; settled card jitter 0.002 mm, pose error 0.01 mm /
0.01 deg; slide at 600 mm/s: steady-state lag 0.08 frames, vx 600 +- 1 mm/s; far-corner book jitter 0.15 mm; fusion 0.01 ms.
**Consequences:** the filter tuning assumes the sim noise (depth 1 mm); real depth noise is larger and the thresholds
(3 mm / 3 deg exit, deadbands) should be revisited with the first real S2 recordings. Replaces `TrackAssigner` in `TrackerCore`.

## D-068 2026-12-18 - Synthetic harness (M2-14): IR renderer, scenarios, what it does not cover

**Decision:** tests/synthetic holds the shared test tooling: `DepthRenderer` (moved from tests/SyntheticDepth.h), `IrRenderer`
(through `TableFrame`/`Lens`: per-pixel ray LUT, 4x4 area sub-sampling with the local LUT Jacobian, exact card-plane / box-slab
intersections so arms occlude cards and cards rest on books, vignette, optional additive "projected content" pattern, Gaussian
blur and sensor noise), `Scenario` (keyframed objects, visibility, ground truth with card support height, `RenderFrame`,
`WriteSession` for `ReplayFrameSource`). Glyph patterns come from OpenCV (`generateImageMarker`); detection in the tests is
the production code, but `HarnessTests` also checks the renderer against OpenCV's own detector (corners within 0.4 px of the
lens projection, 1.0 px at the far edge). Tests run in normal CI (ctest, ~20 s of scenario time with -j8).
**Not covered:** calibration error (the same lens model renders and inverts), rolling-shutter/motion blur, real IR flood
pattern and reflections, real depth noise structure (Gaussian + random dropouts only), printed-tile quiet-zone variation.
Molds (M4) plug in by adding a `Kind` and a depth box/height-map primitive.

## D-069 2026-12-18 - PMTrack C API v1 complete; C6 health check design (M2-10, M2-13)

**Decision:** (1) All functions of docs/06 section 2 exist and are covered by behavioural tests; additions: `pmt_calib_health_check`,
`PMT_CALIB_DRIFT_THRESHOLD_MM` (2 mm), `PMT_STATS_FLAG_CALIB_DRIFT`. The frozen layouts are unchanged: the 4 bytes at offset 60 of
`pmt_stats_ex_t` are an anonymous union of `reserved` (v1 name) and `flags`, so the layout test is untouched; `pmt_stats_t` has no spare
field and carries no flag. (2) `rig.table.cornerMarkersMm` (optional, schema field already existed) is parsed into
`RigProfile::cornerMarkersMm`, entry i = marker id 46+i. (3) The drift is the maximum distance between the mean of the last 8 sightings
of each marker (none older than 30 s device time) and its expected centre. It is evaluated automatically on the first sighting and about
once a second, and on demand (`pmt_calib_health_check`, OSC `health`); a transition to > 2 mm logs a warning and sets the flag.
Not measurable (no rig / no expected positions: PMT_ERROR_CALIBRATION; no marker seen yet: PMT_ERROR_DEVICE). (4) `deviceState` 3 = device
lost / source failure (`IFrameSource::Failed()`); the live watchdog comes with M2-01.
**Consequence:** a rigid shift of the whole table frame is detected; a pure scale error shows as drift too, but the check cannot tell them apart.

## D-070 2026-12-18 - PMTrackService: OSC codec, security model, protocol details (M2-11)

**Decision:** (1) Own OSC 1.0 codec (i, h, f, s, bundles, time tags), strict and bounded (no unknown tags, NUL padding enforced,
nesting <= 4, <= 64 messages, <= 1400 B), fuzzed with 12k random/mutated packets plus 3k hostile datagrams against a live service.
(2) Security: loopback-only sockets by default; remote needs `--allow-remote` + `--allow-ip`; source filtering on input; IPv4
literals only (no DNS); command whitelist, 20 commands/s, no command carries a path. (3) Split bundles: every bundle repeats `/pm/v1/frame`
with the same seq/timestamp and the TOTAL objectCount (tech lead decision; the frozen tags have no part index); receivers complete a
snapshot by counting distinct trackIds. (4) The service links `pmtrack_core` and uses the snapshot observer, so each snapshot is
sent from the perception thread as one bundle (no polling). (5) Additions to docs/06 (to be recorded there by the owner of that file):
`/pm/v1/health f i`, command `acquire_device`, deviceState 3. The 1 Hz stats message is the heartbeat.
(6) `release_device` for a replay stops it (restart = from the beginning), after sending an empty frame. (7) `TrackerCore` catalogue is a
shared_ptr with a generation counter so `reload_catalog` rebuilds the perception path on the next frame (tracks restart).

## D-071 2026-12-18 - CI build fixes: opencv4 without GTK on Linux, -mavx2 on x86 only, keep-going builds

**Context.** SDK CI on `main` was red before the PMTrack merge: `linux-gcc` and `linux-clang` failed inside vcpkg building
`cairo`, and macOS never got far (cancelled). The PMTrack code had only been compiled with MSVC.

**Decision.** (1) `vcpkg.json` lists the opencv4 port's default features explicitly, minus `gtk`. On Linux `gtk` pulls in gtk3
and with it cairo, pango and X11 (105 packages instead of 19); the SDK opens no GUI windows (no highgui, dnn or gapi calls).
Windows and macOS keep exactly the same feature set, so their package ABI and caches are unchanged (checked with a vcpkg dry run).
highgui still builds, without a GUI backend on Linux. When the vcpkg baseline moves, re-check the port's default features.
(2) `-mavx2` is applied only on x86 hosts: clang rejects it on arm64 (Apple Silicon `macos-latest`), and no intrinsics are used.
(3) CI builds with `-- -k 0` so one run reports every compile error. (4) POSIX fixes in the never-before-compiled branches
(`sendto`/`recvfrom` take `size_t`; `<signal.h>` for `kill`). (5) Signed/unsigned fixes found with MSVC C4365/C4245/C4388/C4389
as a local proxy for gcc `-Wsign-conversion` (no Linux toolchain on the dev PC): one was a real int64/size_t division.

**Consequences.** Linux CI builds a 19-package OpenCV; anything needing OpenCV GUI on Linux would have to add `gtk` back.
## D-072 2026-12-18 - Live OAK source is a runtime-loaded plugin with a C ABI (M2-01)

**Decision:** (1) All DepthAI code lives in `pmtrack/oak/OakPlugin.cpp`, built as the separate DLL `PMTrackOak` (option
`PMTRACK_BUILD_OAK_PLUGIN`, default OFF, needs depthai-core v2.32, D-018/D-033). PMTrack loads it at runtime through the plain-C table in
`include/PMTrack/Device/OakPluginAbi.h` (ABI version 1). **Why:** prebuilt depthai-core passes `std::string`/`std::vector` across its DLL
boundary and so needs the dynamic CRT, while PMTrack builds with the static CRT (same reason as `PMSDKOakCamera`, D-044); the plugin keeps
both worlds apart, PMTrack builds and tests with no DepthAI installed, and a v3 port touches only the plugin. (2) `OakFrameSource` (core, no
DepthAI types) owns the watchdog and reconnect: no frame for 1 s or an explicit LOST => link lost; device closed; reopen with backoff
0.5/1/2/4/5 s (capped), forever by default (`retries=N` gives up and sets `Failed()`). A new `IFrameSource::SetLinkListener` lets the tracker
report `deviceState` 3 while the link is down and 1 when frames resume (C API unchanged). (3) Live is selected by an empty `replayPath` (as
frozen in docs/06) or `oak:<options>` (fps, exp, iso, dot, flood, mains, plugin, retries). A missing plugin or camera fails
`pmt_tracker_start` with `PMT_ERROR_DEVICE` ("live device: ..."). (4) The IR image is the **rectified left** frame (aligned with depth),
not the raw mono. (5) Device and USB frame drops are counted from gaps in the device sequence number.
**Status:** host logic fully tested with a fake device (25x repeat stable). The plugin compiles against depthai-core v2.32.0 (win64 package in
`build/deps`) and ran on the OAK-D-PRO-W (USB 3): 1280x800 subpixel depth + rectified-left IR at **30 fps, 0 drops** with the device
post-filters off (option `post=0`, default); with the DEFAULT preset's post-filters on the stereo node tops out at 16 fps. Median filter,
L-R check and queue size do not change the rate. IR intensities are 0..1 (v2.32 API; mA variants deprecated). Still open: 30-minute soak,
unplug/replug on hardware, per-frame dot/flood alternation. Tests must never depend on an installed plugin: with PMTrackOak.dll deployed an
empty source opens the real camera (a service test hung on this), so tests use an explicit missing plugin path.

## D-073 2026-12-18 - Mold templates: canonical pose, file format and cache (M4-02)

**Decision:** (1) **Canonical pose** = the STL's own origin and axes: mm, +Z up, base on z = 0 (within 0.5 mm; otherwise rejected unless
`ground` is set), +X is the canonical X. The tracker will report x, y, theta of that origin, and the Unity twin must use the same
convention. (2) **Template** = square odd grid (n = 2K+1, K = ceil(R/cell)+1 with R the largest vertex distance from the origin, so any
rotation about the origin stays inside), cell 4 mm by default (same as the depth height map), float32 mm, value = maximum surface height at
the cell centre (0 = no model). Rasterised per triangle with barycentric tests, max over triangles, so the result does not depend on triangle
order. (3) **File** `content/objects/<id>/template_<cell>mm.bin`, 40-byte header (magic PMTPLT01, version, n, cell, max height, footprint
area above 8 mm, source hash) plus the heights; no timestamps, so regeneration is byte-identical. (4) **Cache validity** = FNV-1a hash of the
STL bytes plus cell size, ground flag and format version, stored in the header; a missing, corrupt or stale file is regenerated, written to
`*.tmp` and renamed. `pmtrack_template_gen <catalogue> [--cell] [--ground] [--force] [--check]` regenerates all molds; `--check` writes
nothing and fails when stale (for CI). (5) Safety: `model` must be a relative path inside the object folder (no absolute path, no `..`),
STL limits 256 MB / 5 M triangles / finite coordinates within 10 m, templates are validated on read. A model not taller than 8 mm anywhere
is rejected (the depth channel could not see it); a model height more than 2 mm off `heightMm` in object.json is a warning.
`ObjectType::dirPath` (new) holds the folder of object.json. Rasterising 200 000 triangles takes about 80 ms.
**Consequence:** BT-55 (MoldMatcher) consumes `HeightTemplate` (+ `HeightHistogram`, area and max height for gating); the printed molds'
STL files must be exported in this convention.

## D-074 2026-12-18 - Mold matcher: gate, NCC sweep, ICP, NCC polish (M4-03)

**Decision:** `MoldFitter` (an `IObjectFitter`, tried before the book fitter when the catalogue has molds with an STL) works on the filtered
height map. (1) **Gate** per type: footprint area ratio 0.6-1.5, max height within 10 mm, and the **earth-mover distance** of the height
distributions <= 8 mm. A histogram L1 distance was tried first and is wrong: a flat top on a bin edge flips bins under a 2 mm depth bias.
(2) **NCC sweep**: zero-mean NCC of the observed patch against the template rotated by theta (5 deg steps over the symmetry period, then +-5 deg at
0.5 deg around the three best coarse peaks), footprint centroids aligned, NaN cells skipped, cells where neither side is above 8 mm ignored.
(3) The centroid anchor is only good to about a cell, so (x, y, theta) are refined on the NCC with a shrinking pattern search (3 mm / 1 deg down to
0.2 mm). (4) **3-DOF ICP** on the observed points above 8 mm against the template's footprint cells (3D nearest neighbour, trimmed at 14 mm,
closed-form 2D rigid fit) with a free height offset |dz| <= 6 mm for the stereo depth bias. (5) ICP snaps to cell centres and is biased at the sub-cell level, so
the final pose is **polished on the NCC** (1 mm / 0.5 deg down to 0.05 mm) and the residual RMS and dz are re-measured at that pose. (6) Accept if NCC >= 0.75,
RMS <= 3 mm and >= 70 % of the observed points found a partner; best score over types and peaks wins. c2/c4 types are searched over their period and
reported in [0, 360/k). Pose = STL origin and axes (D-073). Confidence = mean of NCC and (1 - RMS/3).
`IObjectFitter::FitWithMap(blob, HeightMapView)` is the new optional entry point (default forwards to `Fit`); `DepthPerception` passes the view.
At runtime templates come from the cache or are generated in memory (`TemplateOptions::writeCache = false`); a bad STL only disables that mold (warning).
**Measured (synthetic asymmetric 80x50x35 mm mold, 1 mm noise, -2 mm bias, 60 random poses):** found 60/60, position error mean 0.26 / max 0.93 mm, angle error mean 0.29 /
max 1.4 deg, about 6 ms per blob with one type and 20 ms with three. **Not yet measured:** real printed molds, real depth noise and edge behaviour; the plan's 2 mm texture
accuracy (M4 acceptance) is a real-rig test (BT-57).

## D-075 2026-12-18 - Kiosk supervisor and plan-8 failure handling, service side (M7-02, M7-03)

**Decision:** (1) **Health flags** (`HealthMonitor`, pure logic): `PMT_STATS_FLAG_LOW_DEPTH` (2) when the smoothed share of play-area cells
with depth drops below 60 % (cleared above 70 %, not in the first 15 frames: sunlight or IR flooding), and `PMT_STATS_FLAG_OVERLOAD` (4) when
perception p95 exceeds 28 ms; while overloaded glyph detection runs on every second frame (depth keeps running), cleared below 0.8 x budget
after at least 150 frames (no flapping). Overload degrade is off for lossless sources so fast replays stay deterministic. Both are additive bits
of `pmt_stats_ex_t::flags` (frozen layout unchanged). (2) **OSC**: additive `/pm/v1/status i` (the flag bits) with every stats message.
(3) **Kiosk supervisor** (`pmtrack/tools/kiosk`, Windows PowerShell 5.1): per-user logon scheduled task (no admin, no service, does not touch
passwords or auto-login, which stays an OS setting) starts `PMTrackService` (waits for "tracker started") and the Unity player and restarts
whichever exits with backoff (1 s doubling to 30 s, reset after a quiet 120 s); service exits 2-5 (arguments, security, rig, catalogue) are
fatal and stop it, as does more than 20 starts of one child in an hour, so a broken install is visible instead of looping. Child arguments are
quoted with the standard Windows rules (PowerShell 5.1's `Start-Process -ArgumentList` does not quote array items; found when a path with a
space was split). **Verified:** ctest 443/443, fault tests 5x stable, kiosk self-test 39/39 (fake children), and the supervisor against the real
PMTrackService: ready detection, restart 1 s after a kill, fatal stop on a corrupt rig in a path with spaces, nothing left running.
**Not done:** the Unity side of plan 8 (app shows "tracking restarting" / low-depth / overload banners and keeps the last state), a cold-boot
test on the kiosk PC, and the 8-hour soak (M7-05). The installer was not run on this PC (it registers a logon task; owner action).


## D-076 2026-12-18 - Bench findings: depth under projection, generic objects, silhouette channel, T_cam_table convention

**Context:** first test on a real bench rig (OAK-D Pro W about 0.93 m above a white, translucent desk top; SMX projector at 1280x720
with keystone; Unity Liquid on top). Depth on the lit table was unusable: the projector light swamps the IR dot pattern (the stereo
cameras see visible light) and the surface biases stereo, so the empty table read as 10-20 mm stripes and patches that drift with the
projected content; with the projector dark the same table fitted a plane to 2 mm.

**Decision (all opt-in; defaults unchanged):** (1) **`GenericFitter`**, last in the depth fitter list and only when the catalogue holds
`object.generic` (class book): any solid non-arm blob no class took becomes a candidate (rectangle pose, min area 2000 mm2). (2) **Empty-table
reference** in `DepthChannel` (`DepthConfig::backgroundFrames`, service `--bg-frames n`): the first n frames are averaged per cell and
subtracted from later ones, cancelling a static surface bias; no blobs while learning; kept across `Reset()`; `RelearnBackground()`.
Service `--depth-threshold mm` too. (3) **`SilhouetteChannel`** (service `--silhouette`, `--silhouette-dark pct`): objects as dark shapes
against the projection in the IR image (median 5 removes the dots; local brightness by max filter; dark below 40 % of it; table grid through a
pixel LUT on the plane z = 0; pieces within 16 mm grouped; area 1500..150000 mm2). Its `object.generic` candidates replace the depth ones of
that type, depth arm zones are ignored in this mode, and frames that carry depth but no IR (the plugin pairs IR only when it has already
arrived) reuse the last result for up to 3 frames. Limits: needs bright content around objects, light objects are missed, hands are objects,
tall objects show parallax. (4) **Rig transform convention: OPEN.** docs (PMArtGen docs/06, rig.schema.json, D-061 text) define T_a_b as
a -> b, so T_cam_table is the camera pose. `pmt::TableFrame`, the SDK C# calibration (`PMSDKTableFrame`, `PMSDKRigMath` composition) and
`pmtrack_replay` use table -> camera; PMArtGen's `ProjectorRig` reads T_proj_table as the pose. The symmetric sim rig hides it. Not changed
here: needs an owner decision before real calibration; the bench rig file states which way each matrix is written.

**Verified:** ctest 449/449 (new `SilhouetteTests.cpp`: detection pose/size, empty/dark/speck rejection, grouping, generic fitter, background
learning and bias cancellation). Live: empty lit table 0 false tracks; three to four dark objects held steady with hands off (0 new tracks in
20 s), projected markers landing on the objects after the convention workaround.

## D-077 2026-12-19 - Rig transform convention: T_x_table maps table -> x (owner decision)

**Context:** D-076 (4) left the convention open: the docs said `T_a_b` maps a into b (so `T_cam_table` would be the camera pose), while
every SDK reader and writer (`pmt::TableFrame`, `RigProfile`, `PMSDKTableFrame`, `PMSDKTablePose`, `PMSDKRigMath`, `pmtrack_replay`) uses
table -> camera / projector. PMArtGen's ArtGen `ProjectorRig` was the only reader that took `T_proj_table` as a pose.

**Decision (owner, 2026-12-19):** follow the code. `T_a_b` maps points FROM b INTO a (`p_a = T_a_b * p_b`): `T_cam_table` and
`T_proj_table` are the OpenCV extrinsics `[R|t]` of the camera / projector; their poses in the table frame are the inverses. The SDK
code is unchanged; this repo's copy of `rig.schema.json` (test data) now says so. PMArtGen side: docs/06 section 1, its schema, ArtGen
(inverts `T_proj_table` to place the Unity camera) and the bench rig file (PMArtGen D-26). The sim rig's matrices are their own inverse,
so no rig file in the SDK changes.

## D-078 2026-12-19 - Exact object outlines (SKIN-01): silhouette contours, tracker frame, /pm/v1/outline, C API

**Context:** the PMArtGen owner approved an "object skin" feature so projection fits each object's real shape (PMArtGen D-27,
board BT-80). Step 1 is the 2D outline on the table plane; height (3D skin) and structured-light scans follow.

**Decision:** (1) `SilhouetteChannel` traces each object group's dark cells (closing radius = half the group gap, so pieces
that were grouped stay one shape), on the mask upsampled 4x, keeps the largest outer contour and simplifies it (Douglas-Peucker,
2 mm, raised until <= 64 points); `ObjectCandidate::outline` holds it counter-clockwise in the candidate's local frame
(`TraceGridOutline`, `ToLocalFrame` are public for tests). (2) `TrackManager` re-expresses it in the frame of the pose it REPORTS
(filtered theta wrapped to the class period: frame + outline reproduce the measured shape even across the 0/180 wrap), takes a new
one every measurement while the object moves and at most every 500 ms while PLACED, and versions it (new version only when the
point count changes or a point moves > 1 mm). (3) `TrackerCore` publishes the outlines of each snapshot under a mutex just before
the snapshot; `GetOutline`, C API `pmt_tracker_get_outline` (additive, `PMT_MAX_OUTLINE_POINTS` 64). (4) OSC, additive:
`/pm/v1/outline i i i i [f f]x1..6` (trackId, version, firstPoint, totalPoints, points) in one bundle after the snapshot, on change
and every 500 ms; at most 16 arguments per message because the Unity v1 decoder accepts no more, so old clients decode and ignore it.

**Verified:** pmtrack_tests 252/252 (new `SkinOutlineTests.cpp`: rectangle on cell edges, L-shape concavity kept, gap bridging,
point limit, local-frame round trip, silhouette outlines of a rotated rectangle and an L within the 4 mm grid, tracker frame across
the theta wrap and the placed freeze, OSC round trip and malformed parts). Live: not yet (needs the projector on).
