# Tasks — ProjectionMappingSDK

## Milestone 1 — Repository setup (2026-07-10) ✅

- [x] Folder structure per spec (`include/PMSDK/<Module>`, `src`, `tests`, `examples`, `docs`, `cmake`, `third_party`)
- [x] Root `CMakeLists.txt` (C++20, options, unified output dirs)
- [x] `cmake/PMSDKCompilerOptions.cmake` (strict warnings, `/W4`·`-Wall -Wextra -Wpedantic -Wshadow -Wconversion`, opt-in WX)
- [x] vcpkg vendored as submodule `third_party/vcpkg` @ `97b19ca`, bootstrapped
- [x] `vcpkg.json` manifest with `builtin-baseline` + `tests` feature (gtest)
- [x] `CMakePresets.json` — Ninja debug/release, clang-*, gcc-*, vs2022
- [x] `pmsdk` library target (output `ProjectionMappingSDK`), export header, version API
- [x] Install/export rules (`PMSDKConfig.cmake`, targets, headers)
- [x] GoogleTest suite: `tests/Core/VersionTests.cpp` (3 tests)
- [x] Example: `examples/NativeExample` (links SDK, checks version handshake)
- [x] CI: GitHub Actions matrix (windows-msvc, linux-gcc, linux-clang, macos) with vcpkg GHA binary cache
- [x] `.clang-format`, `.editorconfig`, `.gitignore`, `README.md`
- [x] Docs: overview, architecture, roadmap, tasks, decisions, ai_handoff
- [x] Local verification: configure + build + ctest (MSVC debug)

## Milestone 2 — Core module (2026-07-10) ✅

- [x] `ErrorCode.h` — stable-valued enum + constexpr `ToString` (backs future C API codes)
- [x] `Status.h` — header-only `Status` + `Result<T>` (no exceptions across boundary)
- [x] `Log.h` / `Logger.cpp` — thread-safe callback facade; silent w/o callback; host sink via `LogCallback`; throwing-callback containment; spdlog deferred (D-008)
- [x] `Config.h` / `Config.cpp` — typed key/value store, shared_mutex, type-mismatch → default
- [x] `Context.h` / `Context.cpp` — root lifecycle object (no globals); owns Logger + Config
- [x] `src/Core/LastError.{h,cpp}` — internal thread-local last-status (errno-style, D-011)
- [x] `src/Core/HandleRegistry.h` — internal generation-checked 64-bit handle registry (D-010)
- [x] `PMSDK.h` umbrella header
- [x] Tests: 44 total (Config 6, Context 4, ErrorCode 3, HandleRegistry 8, LastError 4, Logger 9, Status/Result 7, Version 3)
- [x] NativeExample updated: Context + log callback + config
- [x] Verified: MSVC debug 44/44, release `/WX` 44/44
- [x] Adversarial multi-agent review pass

## Milestone 3 — Math library (2026-07-10) ✅

- [x] `Vector2/3/4`, `Quaternion`, `Matrix4` — header-only, constexpr-friendly, value types
- [x] `Transform` (TRS), `BoundingBox`, `Ray`, `Plane`
- [x] Decide: hand-rolled vs glm-backed internals (glm never in public headers)
- [x] Sub-millisecond ops, low-allocation, SIMD-ready layout (16-byte alignment where useful)
- [x] Exhaustive unit tests (identities, inverses, edge cases: degenerate matrices, zero-length vectors)

## Milestone 4 — Geometry library (2026-07-10) ✅

- [x] `Mesh` data structures
- [x] KD-Tree and BVH implementations
- [x] Ray Intersection utilities
- [x] Bezier Curves and Splines
- [x] UV Mapping utilities

## Milestone 5 — Mesh data structures (2026-07-10) ✅

- [x] Topology-Aware Mesh (`DynamicMesh`)
- [x] Control Grids (`BezierPatch`, `GridWarp`)
- [x] Mesh Optimization (`MeshOptimizer`: Welding and smooth normals)

## Milestone 6 — Warp engine (2026-07-10) ✅

- [x] Interactive warping API using control grids (`DeformationField`)
- [x] Deformation logic for projecting points on mesh (`WarpNode`, `Projector`)
- [x] Integration of Bezier patches into a global Warp field

## Milestone 7 — Blend engine (2026-07-10) ✅

- [x] Edge blending math (gamma, soft-edge gradients)
- [x] Luminance compensation structures
- [x] Black level matching variables

## Milestone 8 — Serialization (2026-07-10) ✅

- [x] Save/Load SDK state to JSON or XML
- [x] Implement serialization for `WarpNode` hierarchy, `Mesh`, `BlendConfig`

## Milestone 9 — Calibration (OpenCV) (2026-07-10) ✅

- [x] Incorporate OpenCV (via vcpkg)
- [x] Implement camera intrinsic/extrinsic calibration helpers
- [x] Implement structured light pattern generation (Gray code)

## Milestone 10 — Public C API (2026-07-10) ✅

- [x] Create `include/PMSDK/C_API.h` exposing core types (mesh, warp nodes)
- [x] Wrap `pmsdk::Warp` operations into `pmsdk_warp_*` functions
- [x] Ensure C-linkage (`extern "C"`) is completely PImpl-based to allow Python/C#/Unity consumption

## Done
- Milestone 18: Performance optimization (SIMD, Multithreading) (2026-07-14) ✅
- Milestone 17: GrayCode Decoder & Triangulation (2026-07-13) ✅
- Milestone 16: Advanced OpenCV calibration wrappers (2026-07-13) ✅
- Milestone 15: Sample applications (Unity Interactive Guided Setup Wizard)
- Milestone 14: Unreal Wrapper
- Milestone 13: Unity Wrapper (`vxpmsdk`)
- Milestone 12: Documentation (Doxygen)
- Milestone 11: Unit tests (full sweep to 90% coverage)
- Milestone 10: Public C API

- Milestone 20: Release packaging (2026-07-14) ✅

## Unity demo overhaul (2026-07-15) ✅

- [x] Diagnosed black projector outputs: warped meshes live in normalized raster space; old 3D-plane + perspective-camera rig rendered them edge-on (D-020)
- [x] Raster-space rig: identity-rotation warp surfaces (16:9 scale), orthographic projector cameras, split-slice RT materials with 10% overlap
- [x] New `PMSDK/UnlitWarp` shader (edge blend writes vertex alpha; Unlit/Texture ignored it)
- [x] New `PMSDKDisplayActivator` (Display.Activate — displays 2/3 were black in builds)
- [x] New `PMSDKVelocityCap` (maxLinearVelocity is not serialized; PhysX restitution overshoot made the demo cube bounce ever higher)
- [x] `PMSDKTestPattern` no longer clobbers screen materials across scene saves (serialized originalMaterial, DontSave runtime objects)
- [x] Demo generator persists RT/materials/physics material as assets (in-memory references died on scene reload)
- [x] Auto-configurator creates the ortho raster rig; culling mask uses the surface's own layer (was hardcoded `Default`)
- [x] Scenes: `WarpAndBlendExample` retrofitted; `ProBuilderMappingDemo` added (ProBuilder stage: wall/pillars/arch/stairs)
- [x] Play-mode verified: both projector outputs show split content with black-falloff blend bands

## On-site calibration P1 (2026-07-16) ✅

- [x] `PMSDKCalibrationManager` — F2 calibration mode, keyboard-only editing (PgUp/PgDn surface, Tab corner/edge, arrows nudge with Shift/Ctrl step scaling, B blend submode, T test pattern, R reset, Ctrl+S save, Esc exit+autosave)
- [x] JSON persistence in persistentDataPath (atomic write, `-calibfile`/`-calibrate` CLI overrides); silent load+apply on boot; auto-enter calibration on first run
- [x] `PMSDKCalibrationOverlay` — corner handles (selected = yellow/pulsing) + projector identify badge on each output
- [x] `PMSDKCalibrationHUD` — operator console on Display 1 (status line, dirty flag, F1 help)
- [x] `PMSDKCornerPinUI` superseded (manager disables it); generator/configurator create "PMSDK Runtime Services" (manager + display activator); both demo scenes migrated
- [x] Play-mode verified end-to-end: nudge → CornerPin → native GridWarp → visible keystone on projector output; save/reload roundtrip works

## On-site calibration P2 (2026-07-16) ✅

- [x] Mouse drag: `Display.RelativeMouseAt` per-display routing (Editor fallback: raw mouse vs focused Game view, distance-gated grab), Alt = fine drag
- [x] Undo: coalesced snapshot stack (0.7 s groups, Ctrl+Z, depth 100), restores corners + blend per surface
- [x] Loupe: hidden service camera renders magnified view around selected corner into RT, shown with crosshair on operator HUD
- [x] Per-projector live thumbnails on operator HUD (0.33 s refresh), click to select, yellow frame on selection
- [x] Blend-zone tint on projector outputs in blend submode (orange = selected edge, cyan = others)
- [x] Fixed: overlay canvas parented under 16:9-scaled surface inherited the scale and pushed zones out of frustum — overlays now live under the manager
- [x] Play-mode verified: pixel-probed orange/cyan bands, handle positions, undo roundtrip, thumbnails + loupe RTs live

## On-site calibration P3 — camera auto-align (2026-07-16) ✅ (simulation-verified)

- [x] `PMSDKGrayCodeDecode` — managed decode bit-compatible with native GrayCode.cpp (colBits+rowBits, MSB-first, Gray→binary, per-pixel white/black threshold, contrast reject)
- [x] `PMSDKHomography` — least-squares planar homography (normal equations, 8x8 Gaussian solve), apply
- [x] `PMSDKCalibrationCamera` — `IPMSDKCalibrationCamera` + `PMSDKSimulatedCamera` (Unity camera → luminance readback, top-left origin)
- [x] `PMSDKAutoAlign` — coroutine: take over surface → show white/black + Gray patterns → capture → decode correspondence → fit camera→projector homography → map target corners to corner-pin
- [x] Manager `A` / `Shift+A` (selected / all), input gated during sweep, HUD status; `AlignSelectedWithTarget` for explicit target quads
- [x] Numeric verify: decode roundtrip 16384/16384 (0 errors), homography reproj 1.9e-6
- [x] Simulated integration verify: recovered identity from skewed corner-pin (err 0.008), explicit sub-rectangle target mapped exactly
- [x] Real-hardware loop: C-API frame readback + native webcam capture source (see below); physical smoke test still pending (no hardware here)

## Calibration hardening — "item 1" (2026-07-16) ✅

- [x] Native robust Gray-code sequence: `GenerateRobustPattern` ([white, black, pattern, inverse, …]), `DecodeRobust` (per-pixel pattern-vs-inverse bits + white/black shadow mask) — replaces fragile global-threshold decoding for real cameras
- [x] Camera capture fixes: `CaptureFrameFlushed` (VideoCapture buffers frames; unflushed captures show the previous pattern), `AddImageFromMemory`, `GetLastFrame` readback, `GetImageCount`, `ClearImages`
- [x] C API: `pmsdk_graycode_get_robust_pattern_count/generate_robust_pattern`, `pmsdk_decoder_capture_frame_flushed/add_image_memory/get_last_frame/get_image_count/clear_images/decode_robust` (raw correspondences for homography auto-align)
- [x] GoogleTest suite `Calibration/GrayCodeDecoderTests.cpp`: identity roundtrip, albedo+ambient robustness, shadow-mask rejection, sequence-length guard, readback/clear — 6/6 green
- [x] Unity: `PMSDKNativeWebcamCamera` (IPMSDKCalibrationCamera over native webcam, per-capture fresh buffers), manager `UseNativeWebcam`/`WebcamIndex`/`WebcamFlushFrames`, `PMSDKAutoAlign.UseInversePatterns` (default on) + managed inverse-pattern decode, `Begin()` failure handling
- [x] Release DLL rebuilt (all 8 new exports verified) and deployed to the Unity plugin folder
- [ ] Physical projector+webcam smoke test (no hardware available here)
- [ ] Known pre-existing failure: `DecoderTests.DecodeAndTriangulate` fails at HEAD too (before this change) — triangulation numerics/environment, investigate separately

## Pro-feature gaps — High items (2026-07-16)

### Perspective corner pin ✅ (unit-tested; runtime pending DLL redeploy)
- [x] Native `Geometry::PerspectiveWarp` (Heckbert unit-square→quad homography), `DeformationType::Perspective`, wired into `DeformationField`
- [x] C API: `pmsdk_warpnode_get_perspectivewarp`, `pmsdk_perspectivewarp_set_corners` (type 3)
- [x] `PMSDKCornerPin` switched from 2×2 bilinear grid to perspective (D-022)
- [x] Tests `Geometry/PerspectiveWarpTests.cpp`: exact corners, center, keystone-vs-bilinear divergence, ApplyDeformation — 4/4 green; full suite 132/133 (only the pre-existing DecodeAndTriangulate fails)
- [ ] Runtime play-mode visual confirm — blocked on DLL redeploy (Unity holds the native plugin lock; needs editor restart)

### N×M grid warp UI ✅ (compiles; runtime pending DLL redeploy)
- [x] `PMSDKGridWarp` runtime component (N×M control points, resample-on-resize, serialized, pushes native GridWarp)
- [x] Calibration grid mode (`G`): select/nudge/drag control points, `[`/`]` cols, `-`/`=` rows, `R` reset; overlay draws lattice handles + lines; loupe + HUD follow the grid point
- [x] Grid persisted in the calibration JSON (enabled/cols/rows/points) and restored on load
- [ ] Runtime play-mode confirm — same DLL-redeploy dependency

Note: grid warp uses only pre-existing native entry points, but the perspective corner
pin needs the new DLL, so both wait on one redeploy + Unity restart.

### Mark-target-rectangle UI ✅ (compiles; runtime pending same DLL redeploy)
- [x] Calibration mark-target submode (`M`): live camera preview on the operator console with 4 draggable/nudgeable corners (`Tab`/arrows/mouse), `A` aligns the projection to the marked rectangle, `R` reset, `M`/`Esc` cancel
- [x] Per-surface target corners with UI→camera-space flip into `AlignSelectedWithTarget`; preview via the shared `IPMSDKCalibrationCamera` (freed before the sweep); persisted in the calibration JSON
- [x] Pure C# (no new native) — but play-mode still gated on the perspective-DLL redeploy since the corner pin runs on entry

### Auto-blend from camera overlap ✅ (core unit-tested; runtime pending DLL redeploy + shared camera)
- [x] `PMSDKAutoBlend.Compute` — detects overlap from per-projector Gray-code correspondence (pixels lit by ≥2 projectors), maps it into each projector's raster, and derives per-edge blend widths via a coverage-histogram scan (rejects corner blobs; robust to sparse sampling)
- [x] `PMSDKAutoAlign.Result` carries the correspondence; align-all (`Shift+A`) runs auto-blend across projectors sharing one camera and applies the widths to each `PMSDKEdgeBlend` (`AutoBlendAfterAlignAll`, default on)
- [x] Verified via edit-mode tests: 2-projector symmetric (~0.33 facing edges, 0 elsewhere), 3-in-a-row (middle gets both edges), no-overlap → 0
- [ ] End-to-end runtime: needs the DLL redeploy AND one camera seeing all projectors (the demo's raster-space surfaces are far apart, so sim can't observe two at once — real webcam is the true test)

## Pro-feature gaps — Medium batch (2026-07-16) ✅ (compiled clean; runtime pending DLL swap + MCP)

- [x] #6 Blend gamma fix — `PMSDKEdgeBlend` sends ramp exponent 1/projectorGamma (default 2.2), fixing the dark overlap seam (D-023); math-proven. Added uniform `_BlackLevel` floor + per-channel output gamma in the `PMSDK/UnlitWarp` fragment pipeline.
- [x] #7 Per-projector color correction — `PMSDKColorCorrection` (per-channel gain/offset + output gamma) driving the shader; no-op by default.
- [x] #8 Output rotation/mirroring — `PMSDKOutputTransform` (0/90/180/270 + mirror X/Y) via shader UV transform, for portrait/ceiling/rear projection; warp/corner-pin unaffected.
- [x] #5 Dense auto-warp — `PMSDKDenseWarp.FitGrid` fits an N×M grid from the camera correspondence (curved surfaces); wired into auto-align via `DenseAutoWarpN` (0 = off). Core logic reasoned against the identity→lattice invariant; numeric test not run this round (MCP link dropped) — re-run when reconnected.
- Verification note: Editor.log shows 0 CS errors and the shader imported clean; blend-gamma is math-proven; auto-blend unit-tested earlier.
- Runtime-verified (2026-07-16, Unity restart): perspective corner pin (visual + math), color correction (tint), output rotation (180° flip) all confirmed in play mode. Fixed a PerspectiveWarp z-flatten issue (retested green; z-fix DLL redeploy deferred — plugin lock). Grid/auto-blend/dense-warp remain unit-verified; mark-target/webcam/hardware still unverified.

**Pro-feature gap list: 8 of 12 done** (all High + auto-blend, blend-gamma, color, rotation, dense-warp).

## Verification & perf (2026-07-16, Unity restart #2)

- [x] Sim closed-loop auto-align with an **off-axis PERSPECTIVE observer** (real-camera
  scenario, not the earlier aligned-ortho identity case): 312 correspondence points,
  **0.39 px** mean reprojection error. Confirms the homography path handles genuine
  perspective sub-pixel. Only physical capture noise remains unverified (needs hardware).
- [x] Warp-readback perf profiled: `PMSDKMeshWarp` per-frame cost per surface ≈ 0.017 ms
  (121 v) / 0.34 ms (2.6k) / 1.34 ms (10k) / 3.2 ms (23k). Compute is fine; the real risk
  was **per-frame `new Vector3[]`+`new Color[]` allocation** (~280 KB/frame at 10k verts ×
  projectors × 60fps → GC hitches).
- [x] Fixed: `PMSDKMeshWarp` now reuses cached vertex/color arrays + `SetVertices/SetColors`
  → steady-state zero per-frame allocation. Render verified in play mode.
- [ ] For very large installs (many 4K projectors × dense grids): consider a GPU warp path
  (vertex displacement from a warp texture) to remove the CPU readback entirely — deferred
  until a real install needs it.
- [x] z-fix DLL redeployed to the nested repo + pushed (nested `02176ef`).

## Projector-pose calibration for object mapping (2026-07-16) ✅
- [x] `PMSDKPoseSolver` — managed LM reprojection solve of projector pose+FOV against Unity's camera (no native/OpenCV conversion, D-024). Closed-loop verified: noise-free = exact recovery (0 px); 0.5% marking noise = ~3 px / 0.03 m / 0.3° FOV.
- [x] `PMSDKProjectorPoseCalibrator` — workflow component (F3): place anchors on the twin, mark each in the output, Space to solve + apply to the projector camera. Wired into `ObjectMappingDemo` (9 anchors on the monument).
- This is the enabler for real-world object mapping: align the virtual twin's projector to the physical projector, then fine-tune with corner-pin/grid warp.

## Demo scenes (2026-07-16)
- [x] `ObjectMappingDemo` — object mapping / spatial AR: projector cam renders a virtual
  twin of a ProBuilder monument directly to its display (content wraps the object faces).
  `PMSDKMappingContentAnimator` drives the mapping content; scene self-contained in the
  nested repo. Verified in play mode. Shows the "true 3D mapping" differentiator.

## Quality + reach batch (2026-07-17) ✅

- [x] Fixed long-red `DecoderTests.DecodeAndTriangulate` — exposed a REAL SDK bug: `cv::triangulatePoints` output depth follows the input points (CV_32F), was read as double → garbage w → always-empty cloud. Plus degenerate test geometry (parallel rays) replaced with convergent geometry (z=10 assertion). Native suite 133/133.
- [x] Unity Test Framework regression suite (`vxpmsdk.Tests.Editor`, 21 tests green): homography, gray decode (+inverse/albedo/shadow), auto-blend (2/3-projector/no-overlap), dense-warp, pose solver, calibration IO, presets, OSC codec. Host project needs the package in manifest `testables`.
- [x] Named presets/cues (gap #10): `pmsdk_preset_<name>.json` siblings of the calibration file; manager `SavePreset/LoadPreset/ListPresets` + `ToggleAB` (pre-load snapshot swap). Keys: Ctrl+1..4 load, Ctrl+Shift+1..4 save, V = A/B. Live-verified (load restores, A/B flips both ways).
- [x] OSC remote (gap #9): dependency-free OSC 1.0 codec (`PMSDKOsc`, unit-tested) + `PMSDKOscServer` UDP listener (background thread → main-thread dispatch) covering calibration/surface/corner/blend/test-pattern/auto-align/presets/AB. Loopback-verified: 5/5 packets received and applied.
- [x] ObjectMappingDemo second projector: `PMSDK_Projector_B` (side angle, Display 3) with its own pose calibrator sharing the 9 anchors — two-angle coverage verified in play mode.

## Final two Low gaps (2026-07-17) ✅

- [x] #12 Test patterns: `PMSDKTestPatterns` static rasterizers — Checkerboard (+overlays), FocusGrid (1-px lattice + diagonals), Convergence (9 crosshair+circle targets), SMPTE-style ColorBars (75% bars + W/K/R/G/B strip), GrayRamp (continuous + 16-step wedge), solids (W/K/R/G/B). `Y`/`Shift+Y` cycles in calibration mode; 6 deterministic pixel tests; ColorBars verified visually on the projector output.
- [x] #11 NDI/Spout interop: `PMSDKExternalContent` (feeds any external texture into all warp surfaces in place of the content RT, per-projector slicing/blend/color intact — verified live: swap + restore). Adapters `PMSDKSpoutIn`/`PMSDKNdiIn` bridge KlakSpout/KlakNDI receivers, in separate asmdefs compile-gated by versionDefines (`jp.keijiro.klak.spout`/`jp.keijiro.klak.ndi`) — zero hard dependency; NOT compiled/tested against the real Klak packages here (none installed). Output side: attach a Klak sender to the projector camera directly.

Pro-feature gap list: **12 of 12 implemented** (caveats: Klak adapters untested without the packages; camera path still needs real hardware).

## Real-hardware two-projector wall blend — VERIFIED (2026-07-17) ✅

The physical projector + webcam loop — the roadmap's last unverified link — ran
successfully on real hardware: two ultra-short-throw 1080p projectors side by side on
the floor, both aimed at one wall with ~15% physical overlap, observed by a Logitech
C270 (640×480 via the native `pmsdk_decoder_*` capture path) from ~4 m back, room dark.
Entirely editor-driven (no build): fullscreen Game-view popups on the projector
displays, `ProBuilderMappingDemo` content.

- [x] End result: single continuous canvas across both projectors; corner-pin fit
  **RMS 0.55 px (left) / 0.57 px (right)** on the 128-px calibration raster
  (1689/3542 and 1452/2420 RANSAC inliers); blend bands coincide by construction;
  animated content crosses the seam without doubling. Calibration persisted to JSON.
- [x] Real-world failure modes found and fixed (none of these exist in simulation —
  details in `docs/ai_handoff.md` and D-025):
  1. **Light spill** (the fit killer): UST projectors light the floor/ceiling; that
     spill decodes into VALID correspondences lying on other planes, and the plain
     least-squares homography inside `PMSDKAutoAlign` is poisoned by them (observed
     reproj 100–2700 px). Fixed with a RANSAC consensus fit (~45–55% inlier rate).
  2. **Frame-based settle is too short on real chains**: projector input lag + webcam
     exposure + USB buffering total hundreds of ms; captures landed on stale patterns
     (intermittent garbage decodes). `SettleFrames=45` + `flushFrames=5` works at
     editor frame rates; a time-based settle in `PMSDKAutoAlign` would be sturdier.
  3. **Webcam auto-exposure vs white/black references**: AE partially equalizes the
     two reference captures (mask starvation with lights on — 47 valid points).
     Lights off is mandatory; exposure lock via the C API would remove the caveat.
  4. **`StartAutoAlign(all)` does not produce a shared canvas**: null-target align
     only recovers each projector's own footprint. Two projectors on one wall need
     slice targets on a common canvas (see `PMSDKWallCanvasAlign` below).
  5. During any sweep the OTHER projector must be blanked and animated content frozen
     (its light modulates the overlap mid-sweep), and overlay badges hidden (they
     project on top of the patterns).
- [x] New game-repo tooling (nested repo `ProjectionMapping-unity/Scripts/`):
  `PMSDKWallCanvasAlign` — F4 hotkey; one Gray-code sweep per projector (other one
  blanked, physics frozen, overlays hidden) → RANSAC camera→projector fits → shared
  canvas from the outer corners of the two observed quads → each projector corner-
  pinned onto its content slice (slice bounds read from the split-slice material
  scale/offset) → analytic blend widths (overlap/slice) → `SaveNow()`.
  `PMSDKFullscreenPreview` (editor) — borderless Game view per non-primary monitor
  via `GameView.showToolbar=false`, left-to-right → Display 2, 3.
- [ ] Upstream candidates: RANSAC option inside `PMSDKAutoAlign`; time-based settle;
  `pmsdk_decoder_set_property` (exposure lock); shared-canvas multi-projector align in
  the package instead of the game repo.

## Canvas-space reference pattern (2026-07-17) ✅

- [x] `PMSDKCanvasReferencePattern` — end-to-end plus + level/vertical reference lines rasterized in SHARED canvas space, fed through `PMSDKExternalContent` so every projector shows its warped slice: lines land straight and seam-continuous on the physical wall even with tilted projectors (addresses the on-wall "horizontal line isn't horizontal" problem from the hardware run). `C` toggles in calibration mode. Deterministic rasterizer test (28/28 suite). Verified in play: skewed pin → pattern pre-warps in raster (i.e. straight on wall); centre plus falls in the overlap of both slices.
- Note: level is relative to the canvas; if the auto-align camera was tilted, verify once against a laser level / chalk line.

## Milestone — per-region black-level compensation (2026-07-21) ✅ IMPLEMENTED

Built (Unity binding; additive twin of the luminance milestone below). See D-028.
Fixes the bright, slightly-yellow band over the projector overlap on DARK content
(doubled projector-black; a multiply cannot touch an additive floor).
- [x] Retain the sweep's all-black capture on `PMSDKAutoAlign.Result.Black`.
- [x] `PMSDKBlackLevelCompensation.Compute` — pure core: camera-space litCount + summed
      floor, high-percentile uplift target, per-projector `deficit/litCount` → signal lift
      via each projector's black→white span, scatter to raster, hole-fill + box-blur + clamp.
- [x] `PMSDKBlackLevelLift` component drives `_BlackLiftTex` / `_UseBlackLift`.
- [x] `PMSDK/UnlitWarp`: uplift `c = c·(1−lift)+lift` at the black-level stage, raster UV1.
- [x] `PMSDKMeshWarp` writes UV1 when a gain OR a black-lift map is active.
- [x] Persist per-surface, quantized + base64 (`PMSDKGainCodec`), in the calibration JSON.
- [x] Manager: `AutoBlackLevelAfterAlignAll` (opt-in) runs it after Shift+A; save/restore.
- [x] EditMode tests: single-region lift-to-overlap, no-lift on uniform full overlap,
      clamp, empty/missing-safe. Core also validated by a standalone compile-and-run harness.
- Residual floor tint left to a per-projector `PMSDKColorCorrection` offset (RGB capture future).

## Milestone — camera-measured luminance compensation (2026-07-21) ✅ IMPLEMENTED

Built (Unity binding; no native change — apply is a shader multiply). See D-027.
- [x] Retain the sweep's all-white capture on `PMSDKAutoAlign.Result.White`.
- [x] `PMSDKLuminanceCompensation.Compute` — pure core: raster luminance from correspondence,
      hole-fill + box-blur, global robust-min target, `gain = clamp(target/measured, gainMin, 1)`.
- [x] `PMSDKLuminanceGain` component drives `_GainTex` / `_UseGainTex`.
- [x] `PMSDK/UnlitWarp`: gain multiply after the blend ramp, sampled by raster UV1.
- [x] `PMSDKMeshWarp` writes UV1 (warped raster position) only while a gain map is active.
- [x] Persist per-surface, quantized + base64 (`PMSDKGainCodec`), in the calibration JSON.
- [x] Manager: `AutoLuminanceAfterAlignAll` (opt-in) runs it after Shift+A; save/restore.
- [x] EditMode tests: flatten-to-target, cross-projector equalize, floor clamp, hole-fill, codec.

Original plan (retained for context):

Why: projectors are brightest at centre and dimmer at the edges (vignetting); a blend
overlap is built from both projectors' dimmest edges, so even a perfect alpha ramp leaves
a visible band (observed on the real wall 2026-07-17). Hand-tuning gamma cannot fix a
spatial brightness difference — it must be measured.

Plan:
1. During the F4/auto-align sweep, keep each projector's all-WHITE capture (already
   taken for the shadow mask — measurement data is free) as a per-projector wall
   luminance map, warped into that projector's raster space via the fitted homography.
2. Normalize: target luminance = min envelope across the canvas (compensation can only
   dim, never add light); derive a per-projector gain map = target / measured.
3. Apply as a small gain texture sampled in `PMSDK/UnlitWarp` (multiply after the blend
   ramp, before colour correct) — reuse the vertex-colour or a dedicated `_GainTex`.
4. Smooth/lowpass the map (webcam noise), clamp gain range (e.g. 0.6..1.0), persist it
   in the calibration JSON per surface.
5. Scope: fixes bright-content banding/unevenness. Explicitly does NOT fix the doubled
   projector-black glow on dark content — that is the separate per-region black-level
   item below.

Pairs naturally with the same branch: RANSAC upstreaming into `PMSDKAutoAlign`,
time-based settle, C-API exposure lock (D-025 upstream list), and N-projector
generalization of the wall-canvas align.

## Blended stereo (SBS 3D) + content-UI canvas (2026-07-17) — nested `SBS` branch

Built and editor-verified; on-wall glasses test pending. DLP-Link cross-projector sync
confirmed stable in the overlap beforehand (the go/no-go gate). Architecture: D-026.

- [x] `PMSDKStereoContentRig` (Content Camera) — two eye textures: `SceneCameras` (parallel
  L/R pair, asymmetric off-axis frusta, zero-parallax at the wall) or `SbsTexture` (halves
  of an SBS video RT). `EyeSeparation`/`ZeroParallaxDistance` tuning; F6 stereo toggle, F7
  source toggle; re-parks screen-space content canvases to the zero-parallax plane in stereo.
- [x] `PMSDKStereoComposer` (per projector) — renders the existing warp surface once per eye
  (MaterialPropertyBlock texture swap, slice scale/offset composed in) and packs into an SBS
  frame via `PMSDK/StereoPack`. Calibration → mono passthrough; sweep/test-pattern packed
  into both halves so F4 runs with 3D SBS mode left on.
- [x] `StereoMappingDemo` scene — calibrated ProBuilderMappingDemo clone (shares the
  calibration JSON) + VideoPlayer→`SBS_Video_RT` (clip slot left empty) + depth objects at
  3/4.5/9 m. Content-UI canvas (`ContentUI` layer, Content-Camera-only) added to both demo
  scenes; fixed a stale grid warp on Left_Screen that the straight title bar exposed.
- [x] Editor-verified: 0.00 px disparity at zero-parallax, −18.7 px crossed at 2 m; both
  eyes warped+blended+packed; clean mono round-trip; console clean.
- [ ] On-wall glasses test (projectors in 3D SBS mode) — the gate before merge to main.
  If depth inverts, swap `_LeftTex`/`_RightTex` in the composer.
- [ ] Upstream candidate: move the stereo composer/rig into the package (currently game-side).

## HoloTrackSDK — Head-Tracked Holographic Projection (independent DLL, 2026-07-21)

Separate product/DLL (D-029). Branch `Head-Tracked-Holographic-Projection-System`. No OAK
hardware on this machine → hardware-free first (D-032). See `docs/holotrack-architecture.md`.

- [x] H1 Docs — D-029..D-032, roadmap entry, architecture doc.
- [x] H2 Core pure logic (all header-only except the Tracker): `Detection`/`PoseKeypoints`,
      `TrackedViewer`/`TrackingState`, `TrackerConfig` (+`CalibrationTransform`), `IHeadFilter`
      + `PassThrough`/`Exponential`/`OneEuro`/`Kalman` + `MakeFilter`, `TrackingStateMachine`,
      `ViewerSelector` (nearest/largest-box, depth gate, hysteresis, stable id, no viewer-hop),
      `HeadEstimator` (pose eyes→nose→neck, else bbox+depth+height), `CoordinateTransform`
      (OAK→world T/R/S + inverse), `OffAxisProjection` (Kooima generalized perspective),
      `Tracker` orchestrator (select→estimate→filter→state→transform→off-axis, velocity +
      prediction extrapolation). `IDetectionSource` interface defined.
- [x] H2 verification — standalone `holotrack_harness` (no gtest dependency): **161/161 checks,
      exit 0**. GoogleTest suite authored too, gated behind `HOLOTRACK_BUILD_GTESTS` (OFF)
      pending a gtest-matching MSVC toolset (prebuilt vcpkg gtest pulls unresolved `__std_rotate`
      under the local link toolset; the pure test target must not drag OpenCV to mask it).
- [x] H3 C-API (`HoloTrack/C_API/Types.h` + `TrackingAPI.h/.cpp`) — opaque `ht_tracker_t`,
      create/destroy/set-config/get-config/push-frame/get-viewer/compute-offaxis/reset +
      version + thread-local last-error; flat POD structs. Build target `holotrack` →
      `HoloTrackSDK.dll` (10 `ht_*` exports confirmed via dumpbin). C boundary smoke-tested in
      the harness.
- [ ] H4 OAK device source behind DepthAI support (spatial MobileNet-SSD, bg thread,
      `IDetectionSource`) + a `SimulatedSource`/recorded source. Live camera is now present;
      smoke test still needs a C++ DepthAI package and model blobs.
- [x] H5 Unity package `com.viitorx.holotrack` AUTHORED (`bindings/unity/com.viitorx.holotrack`):
      `HoloTrackNative` (P/Invoke + blittable structs/enums, lib `HoloTrackSDK`), `PMHTHeadTracker`
      (owns native handle, pumps `IHeadTrackingSource`, zero per-frame alloc), `PMHTSimulatedSource`
      (proxy-transform head, no hardware), `HeadTrackingConfig` ScriptableObject (+`ToNative`),
      `HeadTrackingDisplaySurface`, `HeadTrackedCameraController` (off-axis matrices +
      movementScale/deadZone/max-travel), `HeadTrackingDiagnostics` (overlay + gizmos),
      `HeadTrackingRecorder` (CSV), asmdef `vxholotrack`, package.json, README.
      NOT yet compiled in Unity (no editor session here) — that happens in H6. Known follow-up:
      `HtOffAxis` marshals two float[16]/call (per-frame GC); make blittable/unsafe if it matters.
- [x] H6 Consumer sample in the nested game repo (committed there, `dc18b10`): base project's
      `Packages/manifest.json` references `com.viitorx.holotrack` (file:), `HoloTrackSDK.dll`
      deployed to `Plugins/HoloTrack/` (force-added past the global *.dll ignore, like the PMSDK
      DLL). Scene `HoloTrackDemo` (surface + off-axis camera + sim source + head proxy + 3 depth
      cubes + diagnostics + config asset). Package compiles clean in Unity (0 errors).
      **Play-mode verified**: head at centre → surface NDC.x 0.000, near cube 0.600, far 0.000;
      head +0.8 x → surface stays 0.000 (window anchored), near→0.200, far→0.400 (near/far shift
      OPPOSITE directions) = correct holographic motion parallax. No view-handedness flip needed.
      Gotchas hit: MCP link drops on domain reload (reconnects); `manage_editor(play)` started
      PAUSED so the sim head looked frozen until `EditorApplication.isPaused=false` (AGENTS
      gotcha). MCP screenshot returns white for this scene (built-in pipeline capture quirk —
      reproduces with the default camera too, unrelated to HoloTrack); verification was done
      numerically via NDC projection, which is stronger than eyeballing.
- [x] H4 OAK/DepthAI device source CODE done (live test deferred — no camera here):
      `holotrack::OakDevice` (`include/HoloTrack/Tracking/Device/OakDevice.h`,
      `holotrack/src/Tracking/Device/OakDevice.cpp`) — PImpl `IDetectionSource`; DepthAI pipeline
      (ColorCamera 300² preview + MonoL/R → StereoDepth → `MobileNetSpatialDetectionNetwork`,
      depth-aligned) on a background thread, spatial detections → metres with +Y up. Compiled
      only under `HOLOTRACK_HAVE_DEPTHAI`; otherwise an inert stub (Start fails cleanly), so the
      default DLL is camera-free. Device C-API `HoloTrack/C_API/DeviceAPI.{h,cpp}` (opaque
      `ht_oak_source_t`, is_supported/create/destroy/start/stop/is_running/poll/last_error — 8
      exports, dumpbin-confirmed). Unity `PMHTOakSource` (`IHeadTrackingSource` over `ht_oak_*`,
      same push path as the sim source; warns + no-ops when the DLL lacks DepthAI). CMake option
      `HOLOTRACK_WITH_DEPTHAI` (OFF default) consumes an external `depthai` CMake package by
      default; vcpkg resolution is opt-in via `HOLOTRACK_DEPTHAI_USE_VCPKG` (D-033).
      Verified: default (feature-OFF) DLL builds; harness 180/180 incl. device C-API stub checks;
      Unity C# compiles clean (0 errors). Targets depthai-core v2.x.
- [ ] H4 live: install Luxonis DepthAI C++ (`depthaiConfig.cmake` / `depthai::core`), configure
      with `HOLOTRACK_WITH_DEPTHAI=ON` and `CMAKE_PREFIX_PATH` pointing at that install, supply
      person/face `.blob` files, rebuild + redeploy the DLL (Unity closed — plugin lock), close
      OAK Viewer for exclusive device access, add a `PMHTOakSource` to the scene (replacing the
      sim source), smoke-test with `holotrack_oak_smoke` first and Unity second.
- [ ] H4 first live hologram pass: use **Person** detection mode first, with only a MobileNet-SSD
      300x300 person `.blob`. Do not start with `FaceThenPerson`; add the face blob/mode only
      after person-only proves the DepthAI build, native smoke executable, Unity P/Invoke,
      `PMHTOakSource`, and `PMHTHeadTracker` path.

## HoloTrack H7 — head-tracked SBS-3D integration (2026-07-22)

Design/brief: `docs/holotrack-stereo-integration.md`. SDK-side + game-side rig code DONE; the
ProBuilder scene and live stereo verification are DEFERRED (Unity MCP was disconnected).

- [x] Native stateless `ht_compute_offaxis_eye(pa,pb,pc,eye,near,far,out)` (arbitrary eye, no
      tracker handle) in `TrackingAPI.{h,cpp}`; harness checks it (lateral eye shift skews the
      frustum; eye-on-plane degenerate; null guard). Build feature-OFF green, **harness 180/180**.
- [x] P/Invoke `ht_compute_offaxis_eye` in `HoloTrackNative.cs` + `PMHTHeadTracker.TryComputeOffAxis(
      bl,br,tl,eye,near,far,...)` eye overload.
- [x] Generic package component `HeadTrackedStereoController` — head ± IPD/2 along the display
      right axis → two off-axis frusta on two assigned eye cameras; `ApplySafety`, `swapEyes`,
      rest-eye, `RestoreDefaultProjection`.
- [x] Detection modes: `holotrack::DetectionMode {Person,Face,FaceThenPerson}` (+ `faceBlobPath`,
      `faceFallbackFrames`) in `OakOptions`/`ht_oak_options_t`; `OakDevice` builds face and/or
      person spatial nets on a shared preview+depth and, in FaceThenPerson, prefers the face
      (emitted with its centre as a nose keypoint so `HeadEstimator` uses it directly), falling
      back to the person box after N faceless frames. Stub path intact; feature-gated (untested —
      no DepthAI/hardware). Exposed on `PMHTOakSource`.
- [x] Game-side rig hook (nested repo): `PMSDKStereoContentRig.ExternalEyeMatrices` flag +
      `LeftEyeCamera`/`RightEyeCamera` getters + `EnsureEyeCameras()`; `UpdateEye` skips its own
      shear when driven externally.
- [x] **DONE + play-mode verified (2026-07-22)**: `HoloStereoDioramaDemo` scene (nested repo
      `Scenes/`) built per brief §C — display surface (2.0×1.2, z=0) + rest eye (0,0,+2),
      recessed box as 5 inward walls (robust fallback vs ProBuilder face-flipping), 4-bar bezel,
      3 depth props (z −1.05/−0.55/−0.15), pop-out hero (z +0.25). Wiring: added clean
      `HeadTrackedStereoController.SetEyeCameras(l,r)` API + game-side `PMSDKStereoHeadTrackBinder`
      (rig `SceneCameras`+`ExternalEyeMatrices`+`EnsureEyeCameras`, then binds the rig's eye pair
      to the controller). **Root cause found**: the deployed `HoloTrackSDK.dll` was the pre-H7
      build (missing `ht_compute_offaxis_eye` → EntryPointNotFound); rebuilt feature-OFF
      standalone (no vcpkg/OpenCV needed — 4 files) with all 19 `ht_` exports and redeployed.
      Verified numerically: stereo disparity 0 at window, +far > +near behind, −hero in front
      (crossed) — correct sign, no `swapEyes` flip; motion parallax window-anchored (Δ0), behind
      props shift right (far ≫ near), pop-out shifts opposite; IPD offset exactly 0.06. Console
      clean.
- [x] **Unified full-stack scene DONE + play-mode verified (2026-07-23)**: `HoloProjectionStereoDemo`
      (nested repo) — the first scene combining **projection mapping + SBS 3D + head-tracking**.
      Head-tracked off-axis stereo (HoloTrack drives the rig's eye cameras) flows through the
      two-projector `PMSDKStereoComposer` warp/blend and is packed SBS for 3D projectors — HoloTrack =
      *what* each eye sees, PM = *where* it lands. Built from `StereoMappingDemo`'s projection+SBS
      rig + `HoloStereoDioramaDemo`'s head-track layer (framed diorama, sim head source; OAK a
      one-flag swap). Enabler: `PMSDKStereoHeadTrackBinder.DirectScreenSbs` is now serialized
      (true=direct-to-display, default; false=through the composer — mutually exclusive paths).
      Verified: IsStereoReady + both composers active, 0.06 IPD; projector captures show
      split-sliced/warped/blended/SBS-packed head-tracked content; window-anchored parallax,
      depth-ordered + crossed disparity. Nested commit `c09b4a0`.
- [ ] H4 face/person DepthAI live path still unverified, but the missing-vcpkg-port blocker is
      removed (2026-07-22, D-033): `HOLOTRACK_WITH_DEPTHAI=ON` now consumes an externally
      installed Luxonis `depthai` CMake package by default; vcpkg is opt-in via
      `HOLOTRACK_DEPTHAI_USE_VCPKG=ON` only for machines with a working custom/updated port.
      Added `holotrack_oak_smoke` for hardware polling. Current machine evidence:
      OAK Viewer sees `OAK-D-PRO-W-97` / MXID `14442C10F143D3D200`; feature-OFF build +
      harness green; live test still needs a C++ DepthAI install (`depthaiConfig.cmake`),
      person/face `.blob` files, and exclusive camera access (close OAK Viewer).

Build/run: `cmake --preset vs2022 && cmake --build build/vs2022 --config Release --target
holotrack holotrack_harness`, then run `build/vs2022/bin/Release/holotrack_harness.exe`.

## HoloTrack — phone (ARCore 6DoF) head-tracking source (SCOPED — not started, 2026-07-23)

An alternative viewer-tracking input to the OAK camera: the viewer holds or head-mounts an
**ARCore phone** (Samsung S21 confirmed ARCore-certified) that streams its own 6DoF world pose;
that pose IS the head/eye position for the off-axis render. Decision + rationale: **D-035**.

**Why / when it's worth it.** The phone route trades the camera's device-free magic for
precision and simplicity:
- **Precise, metric, low-drift 6DoF** from ARCore visual-inertial odometry (camera+IMU) —
  ~cm / ~60 Hz. No detection ambiguity (it's the phone), no ML blob, no DepthAI toolchain.
- **Unblocks a working head-tracked demo NOW**, independent of the H4 OAK/DepthAI integration.
- Best fit: **development/testing** (real 6DoF input replacing `PMHTSimulatedSource`),
  single-user/seated/VIP experiences where wearing a device is acceptable, and **ground-truth**
  to measure OAK tracking accuracy.

**Explicit non-goal / caveat.** Do NOT replace the OAK for device-free public installs — the
whole point of the camera path is the viewer wears nothing. The phone tracks the *phone*, so it
must be **head-mounted** (rigid) to equal eye position; hand-held introduces a wobbling offset.
Raw IMU alone is not enough (orientation only; position integration drifts) — ARCore VIO is the
requirement. The S21 has **no ToF** and the base S21 has **no UWB**, so a *fixed* phone
face-tracker would be worse than the OAK — this item is specifically the WORN/6DoF role.

**Scope (subtasks):**
- [ ] `PMHTPhoneSource` (Unity): a new `IHeadTrackingSource` that receives phone pose and emits
  it as the viewer head (bypasses detection/selection; still runs the tracker's smoothing +
  velocity prediction). Drops into the existing source abstraction alongside
  `PMHTSimulatedSource`/`PMHTOakSource`.
- [ ] Transport: reuse the existing `PMSDKOscServer` (or a small dedicated UDP listener) to carry
  pose PC-side; keep it allocation-free per frame.
- [ ] Android pose-streamer app (AR Foundation/ARCore): streams 6DoF pose over UDP/OSC (~100
  lines; well-trodden pattern). The main new artifact.
- [ ] **ARCore→wall coordinate calibration**: ARCore's world frame is arbitrary (session origin).
  Align it to the Unity/wall frame with a rigid transform — reuse the same
  `calibTranslation/Rotation/Scale` mechanism as the OAK→world path (`HeadTrackingConfig`).
  Establish via a known reference (touch phone to wall centre, or an ARCore image anchor on the
  wall).
- [ ] Latency budget: WiFi hop adds ~10–50 ms; head-tracking >50 ms breaks the illusion. Lean on
  the tracker's existing velocity extrapolation; measure end-to-end.

**Effort:** moderate — the Unity source is small (the pipeline was built for pluggable sources);
the Android app + coordinate calibration are the real work. No native/DLL change required.

## Depth-camera 3D / curved-surface mapping (SCOPED — not started, 2026-07-21)

A proper feature project, not a camera swap. Reference device on hand: **Luxonis
OAK-D-PRO-W** (stereo depth + wide FOV). Decision + rationale: **D-034**.

**Why / when it's worth it.** The current auto-align is a 2D planar homography: it needs
only a flat grayscale image of the wall and is already sub-pixel (0.55 px, hardware-run
2026-07-17). On a flat wall the result is limited by projector focus / optics / light
spill — NOT by the camera — so a depth camera does **not** improve the flat-wall blend.
Depth becomes valuable only for problems the current pipeline cannot do:
- **Curved / irregular walls** — reconstruct the actual surface and warp to it, instead
  of hand-gridding in G-mode.
- **Object mapping without a hand-built virtual twin** — scan the real geometry directly
  (today F3 requires modelling the object in Unity first).

**Explicit non-goal:** do NOT add this expecting better numbers on the flat wall. The one
real flat-wall pain point (webcam auto-exposure forcing lights-off) is exposure *control*,
not depth — solved more cheaply by the C-API exposure-lock item (D-025 follow-up), not by
the OAK.

**Hardware note (verified 2026-07-21):** the OAK-D enumerates as `Movidius MyriadX`
(DepthAI/XLink), NOT a UVC webcam, so the current OpenCV `pmsdk_decoder` cannot open it
(probed indices 0–6, all fail). Two ways in: (a) run it in Luxonis UVC mode → appears as a
plain 2D webcam our existing path opens (gains nothing over the C270 — depth unused);
(b) native DepthAI capture source (below), the only way to use its depth.

**Scope (subtasks):**
- [ ] DepthAI capture source: `IPMSDKCalibrationCamera` (or a depth-capable sibling
  interface) backed by the `depthai` runtime over XLink — mono/RGB frames for decode +
  the metric depth map. New third-party dep (`depthai`); keep it behind an optional
  assembly/define so non-depth builds don't require it.
- [ ] Metric camera + projector calibration: camera intrinsics (OAK ships factory
  intrinsics) + projector intrinsics/extrinsics, so triangulation is metric.
- [ ] Wire the native structured-light **triangulation** path into Unity
  (`pmsdk_decoder_decode_and_triangulate` — exists in native, fixed 2026-07-17 CV_32F
  bug, but not surfaced in the Unity flow) → dense 3D correspondence cloud.
- [ ] 3D → warp: fit each projector's warp (dense grid / mesh) to the reconstructed
  surface instead of a planar homography; reuse `PMSDKDenseWarp.FitGrid` where possible.
- [ ] Workflows: curved-wall auto-map and object-scan auto-map (twin-free), analogous to
  the F4 flat-wall flow.
- [ ] Blend/luminance on non-planar surfaces (overlap width varies along a curved seam —
  the measured `PMSDKAutoBlend`/luminance paths already suit this better than the analytic
  constant band).

**Effort:** multi-day; treat as its own milestone. Overlaps the existing backlog item
"auto-align onto true 3D geometry via native stereo triangulation" — this supersedes and
scopes it, with the OAK-D as the reference sensor.

## Multi-Skin single projector (PLANNED — 2026-08-20)

Design: `docs/multi-skin-design.md`; decisions D-036 (multi-skin architecture) + D-037 (skin
editor scene + `PMSDKSkinSet` asset). Skin = one content region on one projector; a
projector may host many skins; each has its own shape (rect/ellipse/polygon/freeform),
geometry, mask, color, opacity, and content source. Authoring in a dedicated Skin Editor
scene; playback via `PMSDKSkinLoader` in any content scene. Native SDK unchanged for v1
(quad skins reuse `PerspectiveWarp`; polygon skins are regenerated Unity meshes).

### M-Sk1 — Foundation
- [x] `PMSDKSkin` + `PMSDKSkinContent` components (SkinShape folded into `PMSDKSkin` as
      `Kind`/`Vertices`/`SoftMask` fields — no separate MonoBehaviour, less inspector noise).
- [x] Rectangle + Ellipse (quad + shader mask) using existing `PMSDKCornerPin`.
- [x] Polygon (Unity mesh regen, ear-clip triangulation, bounding-box UVs;
      `PMSDKSkinMeshBuilder`; caps 32 polygon / 128 freeform).
- [x] `PMSDK/UnlitWarp` extensions (`_ShapeMask`, `_MaskFeather`, `_Opacity`). Ellipse mask
      uses raw mesh UV so `PMSDKOutputTransform` doesn't rotate it.
- [x] Content sources: `Texture`, `RenderTexture`, `VideoClip`, `TestPattern`.
- [x] Editor menu (`Tools > Projection Mapping > Skins > Add Skin > {Rectangle, Ellipse,
      Polygon, Freeform}`). "Convert Projector to Multi-Skin" is a stub in v1 (a projector
      already tolerates sibling skins; M-Sk2 strips the classic split-slice material).
- [x] Unit tests written and **passing**: `PMSDKSkinMeshBuilderTests` (13) +
      `PMSDKSkinTests` (12) = **25/25 green**; pre-existing suites still **38/38** (no
      regressions). Total EditMode 63/63. Test discovery unblocked by dropping the
      redundant `UNITY_INCLUDE_TESTS` define constraint from
      `Tests/Editor/vxpmsdk.Tests.Editor.asmdef` — `includePlatforms: ["Editor"]` already
      keeps tests Editor-only.

### M-Sk2 — Skin Editor scene

Phase A (drawing engine, done 2026-08-20; 24/24 new tests green, 87/87 total EditMode):
- [x] `PMSDKSkinEditorController` — pointer state machine + tool + selection + skin list.
- [x] `PMSDKSkinEditorInput` — keyboard + mouse polling, multi-display routing via
      `Display.RelativeMouseAt`.
- [x] `PMSDKSkinEditorOverlay` — GL immediate-mode outlines + corner handles on the
      projector camera in `OnRenderObject`.
- [x] `PMSDKSkinEditorGeometry` — pure static helpers (pick corner/edge, point-in-polygon
      / -ellipse, build-rect-from-drag).
- [x] `PMSDKSkinEditorHUD` — IMGUI status line + F1 help.
- [x] `SkinEditorOverlay.shader` — trivial vertex-color line/quad shader for GL.
- [x] Draw new rectangle/ellipse via mouse-drag on canvas with `R`/`E` tools.
- [x] Drag corner / drag edge midpoint (both adjacent verts move together) on any skin.
- [x] Arrow-key nudge (Shift=fine, Ctrl=coarse); PgUp/PgDn cycle skins; Tab cycle corners.
- [x] Add default shape (`N`); Delete (`Del`/`Backspace`).
- [x] `Tools > Projection Mapping > Skins > Generate Skin Editor Scene` — writes
      `Assets/PMSDKDemo/SkinEditor.unity` with the full editor rig.
- [x] Bug fix: `PMSDKSkinMeshBuilder` was omitting mesh normals; `PMSDKMeshWarp` reads
      `normals[i]` unconditionally and would crash any Rectangle/Ellipse skin at runtime.
      Now explicit -Z normals per vertex.

Phase B (drawing polish + editor UI, done 2026-08-20; 24 new tests green):
- [x] Polygon click-to-draw (`P` tool; click adds vertex, Enter or near-start click closes).
- [x] Freeform stroke-to-draw (`F` tool; drag traces points at `FreeformSampleSpacing`,
      release closes; <3 verts cancels).
- [x] Insert / remove polygon vertex (`+` / `-` on selected corner's edge / at that corner;
      respects min-3-verts floor; rectangle/ellipse no-op).
- [x] `Ctrl+D` duplicate (offsets by +0.02, new SkinId); `[` / `]` z-order back / forward.
- [x] `X` solo (mutes every other MeshRenderer); `Shift+X` unmute all.
- [x] `Y` / `Shift+Y` cycles the selected skin's test pattern via `PMSDKSkinContent`.
- [x] Extended IMGUI HUD: tool toolbar with active-highlight, skin list (click to select,
      muted glyph), skin inspector (name field, opacity/feather sliders, z-order
      back/fwd + duplicate + solo + pattern-cycle + delete). Canvas-based polish is a
      later refinement, not blocking.

Phase C (save/undo, done 2026-08-20; interim JSON schema; UPM sample deferred):
- [x] Undo/redo with coalesced groups (0.7s window, depth cap 100). Every mutating op
      records before mutating: draw-rect / corner-drag / edge-drag / add-default / delete /
      duplicate / poly-start / freeform-start / vertex-insert / vertex-remove / zorder /
      solo / unmute / pattern-cycle / nudge / load.
- [x] `Ctrl+S` save / `Ctrl+L` load — atomic write via `<path>.tmp` + move; default path
      `Application.persistentDataPath/pmsdk_skinset_default.json`.
- [x] `PMSDKSkinSetJson` — JsonUtility-based round-trip. Reconciles on `SkinId` (in-place
      update, spawn missing, destroy removed).
- [ ] UPM `Samples~/SkinEditor/` — deferred. Local generator already provides the scene;
      the UPM sample would be redundant. Revisit if a UPM-first distribution becomes
      relevant.

### M-Sk2.5 — Persistence + playback (done 2026-08-20; 12 new tests + 123/123 total green)
- [x] `PMSDKSkinSet` ScriptableObject wrapping `PMSDKSkinSetJson.Set`. Methods: capture from
      controller, JSON round-trip, atomic save-to-file (.tmp + move), load-from-file,
      sidecar reload.
- [x] `PMSDKSkinLoader` + `PMSDKSkinBindings` runtime path. Loader precedence: CLI
      `-skinset <path>` > `OverrideJsonPath` > SkinSet sidecar > SkinSet in-memory `Data`.
      Loader is idempotent (safe re-invoke) with `DespawnAll` for cleanup.
- [x] `defaultContent` auto-binding fallback. Bindings ALWAYS beat defaults, per-skin by
      SkinId. Modes covered: Texture / RenderTexture / VideoClip (+ Loop/Mute/StartTime/Rate).
- [x] Extended JSON schema with `warp`, `mask`, `transform`, `color`, `defaultContent` per
      design doc. Version field present for future canonical-tuple migration.
- [x] Editor menus: `Tools > Projection Mapping > Skins > Save Skin Set…` (writes .asset +
      .json sidecar), `Load Skin Set…` (accepts either), `New Empty Skin Set Asset…`.
- Content authors' workflow now works end-to-end (author once, load in any scene).

### M-Sk3 — Content sources v1.1 (done 2026-08-20; 13 new tests + 136/136 total green)
- [x] `Camera` source — per-skin Unity camera → owned RT, restores camera's prior
      `targetTexture` on mode switch / disable.
- [x] `VideoUrl` streaming source — VideoPlayer.source = Url + reuses owned video RT
      + Loop/Mute/StartTime/PlaybackRate.
- [x] `Webcam` source — owns a `WebCamTexture`; EditMode allocates without calling
      `.Play()` to avoid keeping the device open across domain reloads.
- [x] `ExternalTexture` mode + per-skin adapters `PMSDKSkinSpoutIn` (Interop/Spout,
      Klak.Spout receiver) and `PMSDKSkinNdiIn` (Interop/Ndi, Klak.Ndi receiver). Both
      auto-configure their receiver on enable, force ExternalTexture mode, and restore
      prior Mode on disable.
- [x] JSON schema extended: `defaultContent.url` (VideoUrl) and
      `defaultContent.webcamDeviceName` (Webcam) survive round-trip. Camera and
      ExternalTexture preserve mode only (scene refs re-wired at load time).
- [x] `PMSDKSkinBindings.Binding` + `Apply` switch cover all four new modes.

### M-Sk4 — Polish (done 2026-08-20; 16 new tests + 152/152 total green)
- [x] Duplicate (Ctrl+D, already in M-Sk2 B); reorder via up/down arrows in each skin
      list row + `[` / `]` shortcut (M-Sk2 B). Row also gets a visibility toggle (o/-).
- [x] Snap-to-grid: toolbar cycles OFF → 0.05 → 0.10 → OFF; applied inside the corner
      drag path. Snap-to-other-vertices (alignment guides): dashed magenta lines span
      the canvas while a drag is snapping to another skin's vertex X/Y.
- [x] Multi-select (Ctrl or Shift + click on the projector canvas toggles the hit skin
      in `MultiSelectedIndices`); group nudge (arrow keys move the same-index corner
      across every selected skin at once). Multi-selected skins render in cyan in the
      overlay.
- [x] Per-skin visibility toggle (`SetSkinVisibility` + `ToggleVisibilitySelected`;
      row button in HUD). Independent of solo/mute.
- [x] Per-edge soft mask UI + shader (M-Sk4 v1.2, done 2026-08-20; 6 new tests + 158/158
      total green). Shader gains `_MaskFeather4 (T,R,B,L)` with a per-pixel weighted
      formula. `PMSDKSkin.PerEdgeFeatherEnabled` + `EdgeFeather` (Vector4). Scalar
      fallback tiled across all four channels keeps back-compat. Ellipse-only in the HUD
      (the only shape whose shader has a mask). JSON populates `mask.perEdgeFeather`
      when enabled; absent otherwise — legacy files load as scalar.
- [x] Drag-and-drop file assignment (M-Sk4 v1.3, done 2026-08-20; 10 new tests + 168/168
      total green). Editor-only (guarded by `#if UNITY_EDITOR`). Skin list rows +
      inspector drop zone accept OS file drops (image → Texture via `LoadImage`, video
      → VideoUrl file:// URI, .json → controller `LoadFrom`) and Project-window asset
      drops (Texture/RT/VideoClip/PMSDKSkinSet). Utility `PMSDKSkinDragDrop` with pure
      `KindForPath` / `ApplyPath` (runtime-safe) + Editor-only `ApplyObject`.
      Standalone play-mode file drops still need a native plugin — deferred.
- [x] Canvas-based inspector (M-Sk4 v1.4, done 2026-08-20; 11 new tests + 179/179 total
      green). New `PMSDKSkinEditorCanvasInspector` component builds a full UGUI Canvas
      + right-aligned panel on Display 1 (Text/InputField/Slider/Toggle/Button; legacy
      UGUI — no TMP). Auto-hides the sibling IMGUI HUD's inspector while active
      (`PMSDKSkinEditorHUD.DrawInspector`). Attached by default in the generated Skin
      Editor scene.
- [x] UGUI Canvas skin list + drag-reorder (M-Sk4 v1.5, done 2026-08-20; 8 new tests +
      187/187 total green). New `PMSDKSkinEditorCanvasList` component builds a left-side
      Canvas panel with a `VerticalLayoutGroup` of rows. Each row implements
      `IBeginDrag/IDrag/IEndDrag` — drag reorders the hierarchy live, drop commits via
      `PMSDKSkinEditorController.MoveSkinToIndex(skin, targetIndex)` (rewrites every
      skin's z-order so the sort matches the drop position, records an Undo entry).
      Auto-hides the sibling IMGUI list (`PMSDKSkinEditorHUD.DrawList`). Attached by
      default in the generated Skin Editor scene.
- [x] Preset catalog — 10 iconic projection-mapping targets (M-Sk4 v1.6, done
      2026-08-20; 18 new tests + 205/205 total green). `PMSDKSkinPresets.All` +
      `PMSDKSkinEditorController.ApplyPreset` / `ApplyPresetById`. Menu items under
      `Tools > Projection Mapping > Skins > Presets`. Shipping presets: Single
      Rectangle, **Box: 3 Faces Isometric ★**, Box: 2 Faces, Column/Cylinder (3
      strips), Triangular Prism, Facade Grid 3×2, Arch/Tunnel, Dome/Sphere, Star
      (5-point), Diorama Stage. Each preset spawns configured skins with correct
      z-order stack; records a single Undo entry; Replace / Add-alongside / Cancel
      prompt in the Editor menu path.
- [x] Preset catalog — Hexagon (M-Sk4 v1.7, done 2026-08-21; 2 new tests + 207/207
      total green). First regular n-gon; adds a general-purpose
      `RegularNGon(cx, cy, r, n, startAngleDeg)` factory. Menu item "11. Hexagon" at
      priority 360.
- [x] Preset catalog — 7 more shapes (M-Sk4 v1.8, done 2026-08-21; 11 new tests +
      218/218 total green). Honeycomb (7 cells), Human Silhouette, Double Arch,
      Staircase/Ziggurat, Building Corner, Column-N (parametric via EditorWindow
      dialog), Logo Wordmark. New `PMSDKSkinPresets.MakeColumnN(n)` factory and
      `PMSDKSkinPresetsColumnDialog` EditorWindow. Menu items 12-18 at priorities
      361-391.
- [x] Loader corner-pin sync bugfix (M-Sk4 v1.9.1, done 2026-08-21). Widened the
      `PMSDKSkin.Update` re-cache guard to also recover when `cornerPin == null` on
      a quad-kind skin — the loader adds `PMSDKSkin` before `PMSDKCornerPin`, so
      OnEnable's initial cache was landing null and `SyncQuadDeformation` silently
      no-op'd. New EditMode test `Loader_Rectangle_CornerPinReceivesWarpedVertices`.
      219/219 total green. Live-verified in the generated `SkinPlayback.unity` scene.
- [x] Skin Playback scene generator (M-Sk4 v1.9, done 2026-08-21).
      `Tools > Projection Mapping > Skins > Generate Skin Playback Scene` writes
      `Assets/PMSDKDemo/SkinPlayback.unity` with the projector rig + `PMSDKSkinLoader`
      + `PMSDKSkinBindings`. Auto-detects a SkinSet at `Assets/PMSDKDemo/Skins/SkinSet.asset`
      or falls back to the newest-modified `PMSDKSkinSet` in the project. 218/218
      tests still green (generator is Editor-only I/O, no runtime logic to unit-test).

## Next Items / Backlog
- [x] Camera-measured luminance compensation (implemented 2026-07-21 — see milestone above, D-027)
- [ ] Install KlakSpout in a host project and loopback-verify the PMSDKSpoutIn adapter
- [ ] Depth-camera 3D / curved-surface mapping — see the scoped milestone above (OAK-D reference device, D-034)
- [x] True per-region black-level compensation (implemented 2026-07-21 — see milestone above, D-028; `_BlackLevel` uniform floor retained as a manual override)
- [ ] GPU warp path for extreme projector counts / grid density
- [ ] Milestone 19: Plugin SDK
- [ ] Version header generation via `configure_file` if hand-sync becomes annoying (static_assert guards it for now)
- [ ] Code coverage job in CI

## Skin App (single EXE, artist UX) — 2026-11-06

- [x] Image-from-disk content mode (`ImageFile`), JSON round-trip
- [x] Native Windows open-file dialog wrapper (`PMSDKFileDialog`)
- [x] Media picker UI (Video/Image/Pattern/Webcam/None, path, Browse, loop/mute)
- [x] Skin Workspace (editor UX) + Skin Player UI, preview via RT, output camera for Display 2
- [x] Scene switch Player <-> Editor (F10), shader refs for builds, build menu item
- [x] Fix shared-warp-node corner-pin ordering bug (D-038); 219/219 EditMode tests
- [ ] Build the EXE and verify on target PC (videos, 2nd display, first-run seeding)
- [ ] OS file drag-drop, canvas zoom/pan, numeric vertex entry, webcam device picker
- [x] Named skin sets: dropdown in Editor and Player, "My skins" list in the Shape Library, New/Copy (2026-11-06)
- [x] Fix: polygon/freeform skins rendered white (PMSDKSkin never re-cached PMSDKSkinContent) — 2026-11-06
- [x] Output background colour (swatches + hex) in Editor inspector and Player, shared via background.txt

## SkinGen — photo to skin (2026-11-06)

- [x] Design + D-041 (decisions.md), architecture note
- [x] `pmsdk::SkinGen` C++ module: load/decode, segmentation (Alpha / ColorKey / GrabCut / ProvidedMask / Auto), speck + hole cleanup, part split + merge, outlines with holes, mask, bounding quad
- [x] C API `SkinGenAPI.h` (options, extract from file/pixels/memory, accessors, last error)
- [x] Tests: `tests/SkinGen/SkinGenTests.cpp`, `tests/C_API/SkinGenAPITests.cpp`, fixtures `tests/data/skingen_*.png`
- [ ] **Build + run the new tests (needs the vcpkg/OpenCV build; not yet compiled on this machine)**
- [ ] Unity binding: P/Invoke in NativeBindings.cs, `PMSDKSkinFromPhoto` + "Skin from photo" button in the Workspace
- [ ] Unity mask skin (customAlpha mask in `PMSDK/UnlitWarp`) for quad + mask skins
- [ ] Optional: camera-calibrated placement (Gray-code mapping) of the photo outline onto the projector

## Skin App: polygon bug + unsupported video flow (2026-11-16)

- [x] Fix: Polygon tool kept adding points to the previous polygon after switching tools / selecting another skin (PickTool and AppendPolygonVertex now finish the old polygon)
- [x] `PMSDKSkinContent.VideoProblem` event (player error or no start within 10 s)
- [x] `PMSDKVideoConvertFlow`: prompt -> locate FFmpeg -> (install with progress) -> convert to H.264 MP4 -> switch the skin to the converted copy and save
- [x] `PMSDKFfmpeg` / `PMSDKFfmpegJob`; installer bat+ps1 (winget first, else checksum-verified download, user PATH only); `--dry-run` mode
- [x] mkv/flv/mpg/ts/3gp/ogv accepted as video so the converter can fix them; 10 new EditMode tests (229 total)
- [ ] Real install path (no FFmpeg on a machine) verified only by dry-run + URL/checksum checks, not by a full install

## Skin Editor: Focus view for single-screen mapping (2026-11-16)

- [x] Focus view (F3 / button): viewport fills the window; Surfaces and Inspector become overlay drawers; default when only one display
- [x] Surfaces / Inspector toggles also collapse the docked panels in the normal layout
- [x] Output view (F11, was Fullscreen preview): mouse editing works there too, with a key hint
- [x] Clicks on panels/drawers no longer draw or select on the canvas underneath
- [ ] C++ SkinGen first compile: configure failed from memory pressure (parallel compiles killed); rerun with VCPKG_MAX_CONCURRENCY=2 while Unity is closed

## Photo -> skin: verified + wired into Unity (2026-11-16)

- [x] C++ SkinGen built and tested: 22 new tests, 155/155 total (MSVC 19.51 / VS 2026 via Ninja `release` preset; two old-MSVC stubs guarded)
- [x] New DLL + OpenCV dependency DLLs deployed to the nested repo `Plugins/Mapping` (18 DLLs; old single 7.4 MB DLL backed up outside the repo)
- [x] Unity: `NativeSkinGen`, `PMSDKPhotoSkin`, `PMSDKPhotoSkinBuilder`, `PMSDKPhotoSkinDialog` + "Skin from photo..." button; `_AlphaMask` in `PMSDK/UnlitWarp`; `PMSDKSkin.AlphaMaskPath` (JSON `mask.maskFile`); `Background` content mode for hole skins; 237/237 EditMode tests
- [x] Verified in play mode on the statue PNG: mask skin (holes cut) and polygon + background-colour hole skins
- [ ] Parts do not yet default to their own crop of the photo as content (all parts show the same media stretched over their quad)
- [ ] Try the dialog by hand with a real mouse; test on a PC without the VS runtime; static OpenCV build to ship one DLL again

## Auto Adjust Phase 0 + 1 - camera verify-and-refine of one planar skin (2026-11-16, D-044)

- [x] Open decisions O1-O5 answered (viewer-perspective; OAK-D only; PNG = design image; manual corners; RMS <= 3 px / max <= 8 px within <= 4 corrections)
- [x] Baseline before changes: C++ 155/155, Unity EditMode 237/237
- [x] depthai-core v2.32.0 prebuilt (win64, SHA-256 matches GitHub's published digest) in `build/deps/` (not committed)
- [x] `PMSDKOakCamera.dll` (`oakcam/`, option `PMSDK_OAKCAM_BUILD`): OAK-D CAM_A luma frames, exposure/focus lock, factory intrinsics; `pmsdk_oakcam_smoke` tool; imports verified against HoloTrack's depthai-core.dll; deployed to `Plugins/HoloTrack`
- [x] C++ `pmsdk::AutoAdjust` + C API `AutoAdjustAPI.h`: checker layout/render, detection (whole board + per-corner with occlusion), undistortion (perspective + fisheye), Measure, Refine (correction grid), EvaluateWarp
- [x] C++ tests: 25 new (`tests/AutoAdjust/AutoAdjustTests.cpp`, `tests/C_API/AutoAdjustAPITests.cpp`), 180/180 total. Synthetic non-planar room: RMS 1.93 -> 0.12 px (exact corners) and 1.92 -> 0.17 px (rendered images, detect + refine, 4 iterations)
- [x] Unity: quad skins use a 16 x 16 subdivided mesh (fixes diagonal shear on keystoned skins); `PMSDKSkin` correction grid (+ JSON `correction`, loader, undo); `PMSDKMeshWarp` applies it via `IPMSDKWarpOffsetSource`
- [x] Unity: `NativeAutoAdjust`, `PMSDKAutoAdjustNative`, `NativeOakCamera`, `PMSDKOakCalibrationCamera`, `IPMSDKCameraIntrinsicsSource`, `PMSDKAutoAdjust` (coroutine), `PMSDKAutoAdjustPanel` ("Auto adjust (camera)" section in the Workspace inspector)
- [x] Unity EditMode: 8 new tests (`PMSDKAutoAdjustTests`), 2 updated (quad mesh vertex count), 245/245. Synthetic room through the real coroutine: RMS 1.48 -> 0.46 px after 1 correction (stop threshold 0.5 px)
- [x] Play mode (scratch skin set, user set restored): 289-vertex quad follows the native corner pin; a correction grid moves the vertices exactly as computed (centre +0.02/-0.01, corners unchanged); no console errors
- [x] Hardware (from Unity, `PMSDKOakCalibrationCamera`): OAK-D-PRO-W opens in ~2 s, sensor OV9782, 1280x720 luma, factory intrinsics perspective fx ~569 px, 14 coefficients; camera sees the soffit
- [ ] Run `pmsdk_oakcam_smoke` for a frame-rate figure; decide whether 1280x800 (full OV9782) is worth adding
- [ ] Workspace "Auto adjust (camera)" section: built and wired, not clicked with a real mouse yet
- [ ] Phase 0 bench on the real soffit: Gray-code auto-align (`A`) with the OAK as camera needs an OAK path in `PMSDKCalibrationManager` (it only offers the simulated / OpenCV webcam cameras today)
- [ ] Phase 1 acceptance on a real planar facet: RMS <= 3 px within <= 4 corrections, photo recorded in the docs
- [x] Ellipse / photo-mask skins (checker corners are cut by the mask) - done in Phase 2 (masks suppressed while measuring)
## Auto Adjust Phases 2-4 - engineering (2026-11-16, D-045..D-047; hardware testing pending)

- [x] C++ `AutoAdjust/Facets` (white/black facet segmentation, quad fit, corner snap, mm scale), `AutoAdjust/WarpMap` (splat + pull-push), `AutoAdjust/Planes` (RANSAC planes from depth, lens-undistorted rays); C API extended (+ `evaluate_warp_many`)
- [x] C++ tests: 18 new, 198/198 total (folded 3-facet capture, curved warp map with a hole, folded soffit + wall depth, distorted wide-lens wall)
- [x] OAK plugin: optional aligned stereo depth (`enableDepth`, `pmoak_copy_latest_depth`), smoke tool `depth` argument; imports re-verified (47, none missing)
- [x] Unity: `PMSDKCalibrationDisplay` (hide/show/flood with restore), `PMSDKContentGrayCode`, `PMSDKAutoAdjust` (facet snap, Ellipse/mask skins, Adjust all, MeasureSkin, mm score, shape-adapted checker), `PMSDKWarpMapBuilder` + `PMSDKWarpMapFile` + `_WarpMap` shader path, `PMSDKSurfaceFinder`, `IPMSDKDepthSource`, `PMSDKHomography.FitNormalized`, rectangle seam feather, skin facet size + warp map in JSON/loader
- [x] Workspace "Auto adjust (camera)" section: Auto adjust, Adjust all, Snap toggle, Size mm, Build warp map, Clear, Find surfaces (depth)
- [x] Unity EditMode: 11 new (`PMSDKAutoAdjustPhasesTests`, synthetic projection room), 256/256. Synthetic results: facet snap corners within 0.02 raster; Ellipse 0.64 -> 0.29 px = 3.0 mm; warp map 1.24 -> 0.22 px; depth: 3 planes -> 2 skins, unlit plane skipped; Phase 1 room 1.01 -> 0.19 px
- [ ] Hardware (tomorrow): Phase 1 acceptance on one facet; facet snap on the soffit; Adjust all; warp map on a curved/folded skin; Find surfaces with OAK depth (check that aligned depth matches the raw colour image)
- [ ] Workspace buttons clicked by hand; long-running steps (Gray code ~40 captures) show progress only as status text
- [ ] Same-physical-size squares across facets (shared canvas cropped per facet) - not implemented, see D-045
- [ ] Click-to-segment / PNG feature matching - deferred until the user has studied them (plan section P4)

## Auto Adjust sim walkthrough (2026-11-16)

- [x] Explicit sim demo `PMSDKAutoAdjustSimDemo` (images + summary for Phases 1-4)
- [x] Warp map: discard content UV outside 0..1 in `UnlitWarp.shader` (edge streaks), sim mirrors it
- [x] Phase 1: measure / correct the outer band between the last checker corners and the skin edges
      (D-048: `PMSDKSkinEdgeProbe`, border points in the score, keep-corners target from observed corners)
- [ ] Hardware: check the border probe on real facets (margin contrast, neighbouring lit surfaces)

## Auto Adjust hardware run 1: map a marked surface (2026-11-17, D-049)

- [x] OAK-D smoke: 15.0 fps at 1280x720, depth 1280x720 (84 % valid); the tool needs depthai-core.dll on PATH
- [x] User marks the surface on a raw OAK frame (red outline) -> camera mask (`HardwareTest~/mark.json`, `mark_mask.png`)
- [x] `PMSDKSurfaceFinder.MapMarkedSurface` / `PlaceMarkedSkin`: mask -> Gray code -> masked Rectangle skin; stray islands dropped
- [x] `PMSDKWarpMapBuilder.SetCameraRegion`: warp map limited to the marked camera region (glass reflection)
- [x] Fix: probe skin ZOrder stayed outside the projector camera clip range (Find surfaces projected nothing)
- [x] Editor: `Tools/Projection Mapping/Fullscreen Previews/Open On Primary` (borderless Display 1 on the primary monitor, for a duplicated projector)
- [x] Hardware: skin follows the marked band across the folds; warp map makes the grid straight across the fold (photos in `HardwareTest~/`)
- [x] Unity EditMode: 3 new tests (marked L-shape, stray samples, wrong mask size); PMSDKAutoAdjustPhasesTests 16 tests, last full class run before the tolerance change had 15 passing, the changed test + Phase 4 re-run 4/4
- [ ] **AI cutout step**: produce the camera mask from an AI segmentation of the object instead of a hand mark (input = raw OAK frame, output = same mask format); then a Workspace button "Map marked surface"
- [x] Workspace: "Camera photo" + "Map marked surface" buttons; camera region kept per skin (`<skinId>_camera.png`) and reused by "Build warp map" (D-050)
- [x] Panel locks OAK exposure (field "Exposure ms", default 3, 0 = auto) (D-050)
- [ ] Lock the auto-exposure value in place instead of a fixed time (needs a native `pmoak` call + DLL redeploy)
- [ ] Warp-map check (`MeasureSkin` checker) fails on masked skins (checker spans the whole rectangle) - score through the mask or use the decoded samples instead
- [x] Warp map at the default 512 with the camera region: clean grid on hardware (button path, 29,276 samples)
- [ ] Rebuild the EXE and repeat in fullscreen there (the editor run maps the editor's Display 1)
- [ ] Phase 1 (checker Auto adjust) on a single flat facet, border probe on hardware (still open from 2026-11-16)
- [x] Hardware, button path (2026-11-17): Camera photo -> user red mark (2560 x 1440 upscale) -> Map marked surface (116,988 px, 142 stray dropped) -> Build warp map 512 -> grid straight across the fold
- [x] Unity EditMode: 3 more tests (red outline on an upscaled photo, black-and-white mask + bad input, region round trip); PMSDKAutoAdjustPhasesTests 19/19
- [ ] Buttons clicked with a real mouse (run triggered the buttons from code); the Workspace section was hidden (no selection) during the run

## Physical grid spacing on the POP surface (2026-11-17, D-051)

- [x] Investigation: no UV islands; lens already undistorted (reference photo is raw - undistorted copy in `HardwareTest~/`); root cause = camera-perspective warp target (O1)
- [x] `PMSDKSurfaceGeometry` (facet labelling + unfolding), `PMSDKSurfaceMetrics` (per-facet mm report, PASS/FAIL), `PMSDKSurfaceDiagnostics` (PNG), `PMSDKCalibrationGrid` (labelled grid)
- [x] `PMSDKWarpMapBuilder`: `Target` (CameraPerspective default / PhysicalSpacing), `ContentAspect`, `RefinePasses` closed loop, `MeasureSurface`, decode-error neighbour filter; `PMSDKContentGrayCode.Capture(... throughWarpMap ...)`
- [x] Panel: Physical spacing toggle, Content aspect, Show calibration grid, Measure on surface (depth)
- [x] Sim tests `PMSDKSurfaceMetricsTests` (8): unfolding distances, flat tilted plane, folded facets, lens distortion, physical vs perspective map, closed loop, labelled grid, coverage guard
- [x] Hardware: depth cannot resolve the soffit facets at 1.6-2.9 m (see D-051); guard refuses with a clear message
- [ ] Geometry source that works on POP: metric projector-camera calibration + native triangulation (multi-day; see "Depth-camera 3D" milestone)
- [ ] Alternative: OAK IR dot projector + 800p mono depth (native plugin change, DLL redeploy with Unity closed) and re-measure depth quality
- [ ] Once geometry is available: hardware before/after report on the soffit (`SurfaceReports/`), then tune tolerances

## Projector-camera geometry: feasibility (2026-11-17, started)

- [x] Editor fullscreen preview kept on top (Win32 topmost): the chat window had covered the projection during a capture
- [x] Full-raster Gray code at 1024 cells on the soffit: 566,368 correspondences (`HardwareTest~/selfcal_feasibility.py` analysis)
- [x] Projector self-calibration from the essential-matrix constraint (camera intrinsics known; projector f and cy unknown, square pixels, cx = W/2): f = 885 px at 1920 width (throw ratio ~0.46, UST), cy = 1.02 H (bottom lens offset), median reprojection 0.86 px. Note: 2 unknowns / 2 constraints - exact, no redundancy check yet
- [x] Triangulation precision: camera-projector baseline ~1/25 of the distance -> ~5 % depth per Gray step (~100 mm at 1.9 m), moire-dominated residual (`HardwareTest~/triangulation_residual.png`); facets not resolvable with this rig geometry
- [x] User moved the OAK ~1 m right of the projector
- [x] `PMSDKProjectorCalibration` (self-calibration, pose, triangulated depth, save/load), `PMSDKSurfaceFinder.CalibrateProjector` (+ camera regions of marked skins re-derived), builder uses the triangulated depth, panel "Calibrate projector" (D-052)
- [x] Sim tests `PMSDKProjectorCalibrationTests` (3): f / cy / baseline recovered within 1 %, depth 3 mm median, single wall refused, triangulated depth gives the room's planes
- [x] Hardware: f 901 px, cy 1.04 H, baseline 913 mm, 0.46 px; band = one plane; before 154 mm RMS / 13 deg shear -> after 3.27 mm RMS / 0.01 deg (reports + photos in `HardwareTest~/`)
- [x] Unity EditMode full suite 280 tests, 0 failures (5 explicit demos skipped)
- [x] Repeatability: noise 1.5 mm RMS; systematic 7.5 mm RMS bowl toward the band ends (lens model), not a noise floor
- [x] Projector radial distortion checked offline: negligible (k1 0.008); not added (D-053)
- [x] Measured 3D points in `PMSDKSurfaceGeometry` (+ off-surface rejection); rebuilt map 3.14 mm RMS self-measured (old map 8.27 mm)
- [x] Independent check from a 2nd position (C): B-built map reads 8.48 mm RMS (6.68 mm interior) - 3.14 mm not confirmed
- [ ] Ground truth: tape-measure calibration-grid cells on the POP (centre and both ends) to decide which calibration is right
- [ ] Reduce calibration disagreement: joint calibration from two camera positions, or a known length for scale instead of the OAK depth median
- [x] Lower fold edge: off-surface map texels left dark, tolerance 15 mm (D-054); user guide `docs/auto-adjust-user-guide.md`
- [ ] Independent ground truth: tape-measure several cells on the POP (centre vs both ends) with the calibration grid shown
- [ ] Mount the OAK rigidly (it was bumped once; recalibrate after any move)
- [ ] The skin footprint includes a thin side face under the band's right edge (ragged grid there): trim the mark or let the geometry exclude non-root facets
- [ ] Rebuild the EXE and repeat in it; click the new buttons with a mouse
- [x] Phone photo check (3rd viewpoint): lines straight (1.7 px), horizontal spacing uniform within ~0.03 cell; vertical spacing not resolvable from that photo

## One-click calibration of hand-drawn skins (2026-11-17, D-055) - simulation done, hardware tomorrow

- [x] Polygon / Freeform warp maps (UV1 raster, shader enable, ContentToRaster)
- [x] Camera region from the skin's own capture; moved-rig detection (epipolar error); probe never saved/loaded
- [x] Panel: Calibrate all skins / Calibrate selected skin (+ Advanced section label); guide `docs/auto-adjust-user-guide.md` (incl. hardware checklist)
- [x] Sim tests: polygon build path, polygon physical map, stale detection, probe capture
- [ ] Hardware: checklist in the user guide section 7 (drawn Rectangle + Polygon, Calibrate all skins, photo + tape, bump test)
- [ ] Panel flow exercised end to end only on hardware (synthetic camera cannot self-calibrate)
- [x] Fix (2026-11-18): panel still greyed out Build warp map / Measure on surface for Polygon/Freeform skins
  (`PMSDKAutoAdjustPanel.Bind`); hint text no longer says "Rectangle and Ellipse only". Auto adjust stays Rectangle/Ellipse.
- [x] Hardware run 2026-11-18: Calibrate all skins works; specks / black dots in the map -> D-056 despeckle + robust depth (sim + offline on the real map)
- [ ] Hardware: re-run Calibrate all skins on the POP polygon with D-056 and check the build report (was FAIL 211 mm RMS)
- [ ] Find the source of the wrong samples: re-run gave a blotchy strip along the band / upper-face fold (FAIL 335 mm);
  sample dump (`<id>_decoded.csv`, `<id>_samples.csv`) added - analyse it after the next run
- [x] D-057: reuse the previous projector lens when the camera moved; reject impossible lenses (sim 6/6)
- [x] Hardware: recalibrated at the new camera position - self-calibration wrong again (674 px)
- [x] D-058: fixed projector lens (Advanced) + simplified inspector (sim tests)
- [ ] Hardware: enter lens 923 / 1103, Calibrate projector (check baseline vs tape), Calibrate selected skin
- [x] D-059: lens learned automatically from all camera positions (no typing); enclosed black patches filled; probe no longer left in the skin list
- [ ] Hardware: Calibrate projector + Calibrate selected skin with D-059; check baseline vs tape and the grid photo
- [ ] Outer margin of a skin (no camera samples) is extrapolated and can look wavy - decide: keep, or clip to the measured area
- [ ] Idea from user: two cameras (left / right, overlapping centre) - not designed yet

## PMTrack skeleton (M1-07, 2026-12-17, D-060)

- [x] `PMTRACK_BUILD` option + `pmtrack/` module (target `pmtrack` -> `PMTrackSDK`), stdlib only
- [x] C API headers `include/PMTrack/C_API/{Types.h,TrackerAPI.h}` (+ `Core/Export.h`, `Core/Version.h`)
- [x] Stub implementation: version, last error, config default/validate, create/destroy, stub start/stop/get_objects/get_stats
- [x] GoogleTest suite `pmtrack_tests` (API behaviour + struct layout pins), 18 tests
- [x] `.github/workflows/ci.yml`: matrix configures with `-DPMTRACK_BUILD=ON`
- [ ] CI run on win/linux/mac (needs a push; unverified)
- [ ] Next: M2-02 threading + double-buffered snapshots; device source (DepthAI) card

## PMTrack core (M1-08, M2-02, M2-08, M2-12; 2026-12-18, D-061)

- [x] M1-08: rig profile loader (`pmt::RigProfile`), header-only `pmt::Lens`, `TableFrame`, `ReadabilityMap`; `rigProfilePath` wired into create; `pmt_tracker_reload_rig`
- [x] M2-02: `IFrameSource` + `SyntheticFrameSource`, 3-slot drop-oldest `FrameRing`, capture + perception threads, double-buffered `SnapshotBuffer`, `StatsCollector` (fps, p50/p95, latency, drops), no per-frame allocation (tested)
- [x] M2-12: `pmt::log` + rotating daily file sink (7 days, default `logs/`), `pmt_log_configure`/`pmt_log_set_callback`, `pmt_tracker_copy_debug_image`, `pmt_tracker_get_stats_ex`
- [x] M2-08: `pmt::Catalog::LoadDir`, glyph map, `pmtrack_catalog_check` tool (ctest: v1 passes, 3 broken samples fail), `cataloguePath` wired into create
- [~] M2-01: live OAK device source: host side done (`OakFrameSource`, watchdog, reconnect, deviceState 3, D-072); plugin `pmtrack/oak` written but not yet compiled/run (needs depthai-core v2.32 + camera)
- [ ] Calibrate the readability map with measured S1 data (plan C5); real perception replaces the placeholder in `TrackerCore::Process`
- [ ] C# binding: add the new functions (stats_ex, copy_debug_image, reload_rig, log_*)

## PMTrack replay and depth perception (M2-03..M2-06; 2026-12-18, D-063..D-065; branch feat/pmtrack-perception)

- [x] M2-03: `SessionReader`/`SessionWriter` (format v1), `ReplayFrameSource` (timed / fast lossless / loop), `SessionRecorder`, `pmt_record_start/stop`, `deviceState` 2 = replay finished; tests: bit-exact read of a Python-written session, round trip, recorded synthetic session replays identically, deterministic replay
- [x] M2-04: `DepthChannel` (ray LUT, 4 mm height map, 3-frame median, hole fill, threshold, morphology, components, oriented rectangle, sample-based pose); 4.3 ms per 1280x800 frame
- [x] M2-05: `ClassifyArms` + `OcclusionZone`, exposed through `TrackerCore::LastPerception()`; OCCLUDED hold in the placeholder tracker
- [x] M2-06: `BookFitter` (+ catalogue size/height ranges), `IObjectFitter` extension point, `DepthPerception`, `TrackAssigner` placeholder; real depth path wired into `TrackerCore` when a rig matches the frame size
- [x] `pmtrack_replay` tool (+ optional `pmtrack_replay_smoke` ctest) and a synthetic depth renderer for tests (`tests/SyntheticDepth.h`)
- [ ] First real table recording: check the rectified-intrinsics approximation (D-065.1) and the plane (C1)
- [x] M2-07 fusion tracker, glyph channel: done on feat/pmtrack-tracking, see below; mold fitter (M4) still open
- [ ] C# binding: `pmt_record_start/stop`, `deviceState == 2`

## PMTrack card channel, tracking, synthetic harness (M2-07, M2-09, M2-14; 2026-12-18, D-066..D-068; branch feat/pmtrack-tracking)

- [x] M2-14: synthetic harness `pmtrack/tests/synthetic` (`IrRenderer` through the real CAM_B lens, `Scenario` builder with motion/visibility/occluding arms/cards on books, `WriteSession`), self-tests `HarnessTests`; `SyntheticDepth.h` moved there
- [x] M2-07: `CardChannel` (ArUco 4x4_50 + sub-pixel edge-fit pose on the table plane, size check +-15 %, catalogue mapping, corner markers 46..49 separate, full frame every 2nd frame + ROI, support height from the depth height map); 4.4 ms full / 2.0 ms ROI frame; centre 0.04 mm / 0.09 deg, mid 0.08 mm / 0.15 deg, edge 0.29 mm / 0.36 deg (synthetic)
- [x] M2-09: `TrackManager` + `OneEuro` (replace `TrackAssigner`, removed), full state machine incl. OCCLUDED / LIFTED / REMOVED, unit test for every transition + 6 scenario tests + 3 end-to-end replay tests through `TrackerCore`
- [x] `TrackerCore::ProcessRealPath`: depth and cards per frame, IR-only / depth-only frames supported; `PerceptionSummary` card fields + `cornerMarkers`
- [ ] First real S2 recording: retune card `threshConstant` / refinement window and tracker thresholds for real blur and depth noise (D-066/D-067 consequences)
- [x] C6 health check: done in M2-13 (below)
- [ ] Mold fitter (M4) as an `IObjectFitter` + harness `Kind::Mold`
- [ ] C# binding: nothing new in the C ABI (struct layouts unchanged); states LIFTED/REMOVED now occur in snapshots

## PMTrack service, full C API, health check (M2-10, M2-11, M2-13; 2026-12-18, D-069/D-070; branch feat/pmtrack-service)

- [x] M2-13: C6 corner-marker drift (`RigProfile::cornerMarkersMm`, `TrackerCore::HealthCheck`, `pmt_calib_health_check`, stats_ex flag); 0 mm -> 0.4 mm measured, 5 mm shift -> 5 +- 0.5 mm flagged
- [x] M2-10: full C API verified by tests (objects, stats, images, reload_rig, record, latest_seq), Doxygen on every function, `pmtrack/README.md`
- [x] M2-11: `PMTrackService.exe` (CLI, localhost-only, allowlist for remote, OSC v1 out/in, validation, exit codes), `PMTrackOscDump`, OSC codec + 12k fuzz test, e2e UDP tests
- [x] `deviceState` 3 = device lost (hook `IFrameSource::Failed`), `reload_catalog` in `TrackerCore`
- [~] M2-01 live OAK source: see above (D-072)
- [ ] Record `/pm/v1/health`, `acquire_device`, deviceState 3 in PMArtGen docs/06 (additions)
- [ ] CI on Linux/macOS (service compiles via `#ifdef`, not verified here)

## Table calibration C1-C4 for PMArtGen (2026-12-18, D-062, branch feat/calib-table)
- [x] C1 `PMSDKTableFrame`: plane RANSAC + 4 corner markers, metric scale from marker distances (sim: < 1 mm / 0.1 deg with 0.3 px, 3 % depth error)
- [x] C2 `PMSDKTablePose`: camera rays x table plane -> planar PnP (homography RANSAC + LM, fixed lens) (sim: 0.03 mm / 0.005 deg, 0.43 px per axis)
- [x] C3 `PMSDKTableValidation`: 5 x 3 crosshairs + step points, residual report JSON/PNG, 2 mm median / 3 mm max
- [x] C4 `PMSDKRigProfileExport`: rig_calibration.json (pmartgen.rig/1), loader, exact round trip, schema check
- [ ] Rig: marker detector (OpenCV ArUco DICT_4X4_50, ids 46-49) behind `IPMSDKMarkerDetector`
- [ ] Rig: run C1-C4 on the mounted table; check the SMX lens (f ~901-923, cy ~1.02-1.04 H) and the 2 mm / 3 mm validation
- [ ] Rig: native undistortion of the OAK rational-14 model through `PMSDKTableCalibration.TryUndistort`
- [ ] Editor UI / wizard calling C1-C4 (PMTrack calibration wizard, PMArtGen M1)

## CI build fixes (2026-12-18, D-071, branch ci/linux-no-gtk, PR #15)
- [x] opencv4 without `gtk` on Linux (cairo build failure on the runners)
- [x] `-mavx2` only on x86 (arm64 macOS runners)
- [x] CI keep-going builds (`-- -k 0`)
- [x] POSIX socket/process fixes; sign-conversion fixes (MSVC C4365 proxy)
- [ ] All four CI jobs green (windows-msvc, linux-gcc, linux-clang, macos-clang)
- [ ] Doxygen deploy: enable GitHub Pages (Settings -> Pages -> Source: GitHub Actions), owner action
- [x] M4-02: STL -> height-map template generator + cache (`MoldTemplate`, `pmtrack_template_gen`, D-073), 19 tests
- [x] M4-03: `MoldFitter` (gate, NCC sweep, pattern-search refinement, ICP, NCC polish), `IObjectFitter::FitWithMap`, wired into `DepthPerception`, 11 tests (D-074)
- [x] M7-02 (service side): kiosk supervisor `pmtrack/tools/kiosk` (logon task, restart/backoff, fatal-exit stop, quoting fix), self-test 39/39 (D-075)
- [x] M7-03 (service side): `HealthMonitor` low-depth + overload flags, glyph detection halved under overload, `/pm/v1/status`, fault tests (D-075)
- [ ] M7-03u (Unity side): banners for deviceState 3 / low depth / overload, keep last state, reconnect after a service restart
