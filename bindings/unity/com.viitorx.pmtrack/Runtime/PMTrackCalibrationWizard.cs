using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Threading;
using vxpmsdk.Components;

namespace ViitorX.PMTrack
{
    /// <summary>Lifecycle steps of <see cref="PMTrackCalibrationWizard"/>.</summary>
    public enum CalibrationWizardStep
    {
        Idle = 0,
        ReleasingDevice = 1,
        Calibrating = 2,
        ExportingRig = 3,
        ReloadingRig = 4,
        Completed = 5,
        Failed = 6,
        WaitingForCamera = 7,
        Capturing = 8
    }

    /// <summary>Control surface for releasing/re-acquiring the camera and reloading the rig profile in PMTrack.</summary>
    public interface IPMTTrackerControl
    {
        bool ReleaseDevice(out string error);
        bool AcquireDevice(out string error);
        bool ReloadRig(out string error);
    }

    /// <summary>
    /// Non-blocking extension of <see cref="IPMTTrackerControl"/> polled once per frame from Unity's main thread
    /// without <c>Thread.Sleep</c>.
    /// </summary>
    public interface IPMTAsyncTrackerControl : IPMTTrackerControl
    {
        bool BeginRelease(out string error);
        bool PollRelease(out bool ready, out string error);
        bool BeginAcquire(out string error);
        bool PollAcquire(out bool ready, out string error);
    }

    /// <summary>
    /// Adapter for OSC-backed trackers: sends <c>release_device</c>, <c>acquire_device</c>, and <c>reload_rig</c>
    /// via a command sender delegate (e.g. <c>PMTrackOscSource.SendCommand</c>), and confirms device state
    /// transitions via <paramref name="getState"/> before completing. Supports both non-blocking frame-polled
    /// (<see cref="IPMTAsyncTrackerControl"/>) and synchronous (<see cref="IPMTTrackerControl"/>) execution.
    /// </summary>
    public sealed class OscTrackerControl : IPMTAsyncTrackerControl
    {
        public const double DefaultConfirmTimeoutSeconds = 5.0;

        private readonly Func<string, bool> _sendCommand;
        private readonly Func<string> _getLastError;
        private readonly Func<TrackingState> _getState;
        private readonly Func<double> _clockSeconds;
        private readonly double _timeoutSeconds;
        private readonly bool _isReplayOrSynthetic;
        private readonly int _pollSleepMs;

        private double _releaseDeadline;
        private double _acquireDeadline;

        public OscTrackerControl(
            Func<string, bool> sendCommand,
            Func<string> getLastError = null,
            Func<TrackingState> getState = null,
            Func<double> clockSeconds = null,
            double timeoutSeconds = DefaultConfirmTimeoutSeconds,
            bool isReplayOrSynthetic = false,
            int pollSleepMs = 10)
        {
            _sendCommand = sendCommand ?? throw new ArgumentNullException(nameof(sendCommand));
            _getLastError = getLastError;
            _getState = getState;
            _clockSeconds = clockSeconds ?? DefaultClock;
            _timeoutSeconds = Math.Max(0.0, timeoutSeconds);
            _isReplayOrSynthetic = isReplayOrSynthetic;
            _pollSleepMs = Math.Max(0, pollSleepMs);
        }

        private static readonly Stopwatch DefaultStopwatch = Stopwatch.StartNew();
        private static double DefaultClock() => DefaultStopwatch.Elapsed.TotalSeconds;

        public bool BeginRelease(out string error)
        {
            if (!Send("release_device", out error)) return false;
            _releaseDeadline = _clockSeconds() + _timeoutSeconds;
            return true;
        }

        public bool PollRelease(out bool ready, out string error)
        {
            if (_getState == null || _getState() == TrackingState.Stopped)
            {
                ready = true;
                error = "";
                return true;
            }
            if (_clockSeconds() >= _releaseDeadline)
            {
                ready = false;
                error = $"Timed out after {_timeoutSeconds:0.0} s waiting for PMTrack to release the camera (deviceState != Stopped).";
                return false;
            }
            ready = false;
            error = "";
            return true;
        }

        public bool BeginAcquire(out string error)
        {
            if (!Send("acquire_device", out error)) return false;
            _acquireDeadline = _clockSeconds() + _timeoutSeconds;
            return true;
        }

        public bool PollAcquire(out bool ready, out string error)
        {
            if (_getState == null || _isReplayOrSynthetic || _getState() == TrackingState.Tracking)
            {
                ready = true;
                error = "";
                return true;
            }
            if (_clockSeconds() >= _acquireDeadline)
            {
                ready = false;
                error = $"Timed out after {_timeoutSeconds:0.0} s waiting for PMTrack to re-acquire the camera (deviceState != Tracking).";
                return false;
            }
            ready = false;
            error = "";
            return true;
        }

        public bool ReleaseDevice(out string error)
        {
            if (!BeginRelease(out error)) return false;
            while (true)
            {
                if (!PollRelease(out bool ready, out error)) return false;
                if (ready) return true;
                if (_pollSleepMs > 0) Thread.Sleep(_pollSleepMs);
            }
        }

        public bool AcquireDevice(out string error)
        {
            if (!BeginAcquire(out error)) return false;
            while (true)
            {
                if (!PollAcquire(out bool ready, out error)) return false;
                if (ready) return true;
                if (_pollSleepMs > 0) Thread.Sleep(_pollSleepMs);
            }
        }

        public bool ReloadRig(out string error) => Send("reload_rig", out error);

        private bool Send(string cmd, out string error)
        {
            if (_sendCommand(cmd))
            {
                error = "";
                return true;
            }
            string last = _getLastError != null ? _getLastError() : "";
            error = string.IsNullOrEmpty(last) ? $"Failed to send '{cmd}' command to PMTrack." : last;
            return false;
        }
    }

    /// <summary>
    /// Adapter for an in-process tracker: stops the tracker to release the OAK device, restarts it to re-acquire,
    /// and calls <c>ReloadRig</c> after <c>rig_calibration.json</c> is exported.
    /// </summary>
    public sealed class InProcessTrackerControl : IPMTAsyncTrackerControl
    {
        private readonly Func<bool> _start;
        private readonly Action _stop;
        private readonly Func<bool> _reloadRig;
        private readonly Func<string> _getLastError;

        public InProcessTrackerControl(Func<bool> start, Action stop, Func<bool> reloadRig, Func<string> getLastError = null)
        {
            _start = start ?? throw new ArgumentNullException(nameof(start));
            _stop = stop ?? throw new ArgumentNullException(nameof(stop));
            _reloadRig = reloadRig ?? throw new ArgumentNullException(nameof(reloadRig));
            _getLastError = getLastError;
        }

        public bool BeginRelease(out string error) => ReleaseDevice(out error);
        public bool PollRelease(out bool ready, out string error) { ready = true; error = ""; return true; }
        public bool BeginAcquire(out string error) => AcquireDevice(out error);
        public bool PollAcquire(out bool ready, out string error) { ready = true; error = ""; return true; }

        public bool ReleaseDevice(out string error)
        {
            _stop();
            error = "";
            return true;
        }

        public bool AcquireDevice(out string error)
        {
            if (_start())
            {
                error = "";
                return true;
            }
            error = GetErr("Failed to re-acquire device in-process.");
            return false;
        }

        public bool ReloadRig(out string error)
        {
            if (_reloadRig())
            {
                error = "";
                return true;
            }
            error = GetErr("Failed to reload rig profile in-process.");
            return false;
        }

        private string GetErr(string fallback)
        {
            string last = _getLastError != null ? _getLastError() : "";
            return string.IsNullOrEmpty(last) ? fallback : last;
        }
    }

    /// <summary>Inputs for a C1–C4 table calibration run.</summary>
    public sealed class CalibrationInput
    {
        public string RigId = "pooltable-8ft";
        public double PlayWidthMm = 2235.0;
        public double PlayHeightMm = 1118.0;
        public string CameraName = "CAM_A";
        public string CameraSensor = "OAK-D-PRO-W";
        public string CameraDistortionModel = "pinhole";
        public double[] CameraDistortion = Array.Empty<double>();
        public PMSDKPinhole CameraPinhole;
        public string ProjectorId = "P1";
        public string ProjectorModel = "SMX-MX-LK4800ST";
        public PMSDKPinhole ProjectorPinhole;
        public IList<PMSDKTableMarker> Markers;
        public ushort[] DepthMm;
        public IList<PMSDKVec2d> GrayCodeCameraPx;
        public IList<PMSDKVec2d> GrayCodeProjectorPx;
        public IList<PMSDKValidationTarget> ValidationTargets;
        public IList<PMSDKVec2d> ValidationCameraLandingPx;
        public double ValidationMedianLimitMm = 2.0;
        public double ValidationMaxLimitMm = 3.0;
        public string OutputPath = "";
    }

    /// <summary>
    /// Captures live calibration inputs (depth frame, corner markers, Gray-code correspondences, validation landings)
    /// after PMTrack has released the OAK camera.
    /// </summary>
    public interface ICalibrationCapture
    {
        bool Capture(CalibrationInput template, out CalibrationInput captured, out string error);
    }

    /// <summary>
    /// Documented stub for live OAK + Gray-code capture on top of <see cref="PMSDKOakCalibrationCamera"/>.
    /// <c>com.viitorx.pmsdk</c> provides <see cref="PMSDKOakCalibrationCamera.CaptureDepth"/> and
    /// <see cref="PMSDKOakCalibrationCamera.CaptureLuminance"/>, but has no native ArUco detector
    /// (<see cref="IPMSDKMarkerDetector"/> must be supplied by the host) and Gray-code projector sweeps are
    /// coroutine-driven in <c>PMSDKCalibrationManager</c>.
    /// </summary>
    public sealed class PMSDKOakCalibrationCapture : ICalibrationCapture
    {
        private readonly IPMSDKMarkerDetector _markerDetector;

        public PMSDKOakCalibrationCapture(IPMSDKMarkerDetector markerDetector = null)
        {
            _markerDetector = markerDetector;
        }

        public bool Capture(CalibrationInput template, out CalibrationInput captured, out string error)
        {
            captured = null;
            if (_markerDetector == null)
            {
                error = "Live OAK calibration capture requires a host IPMSDKMarkerDetector (ArUco DICT_4X4_50 ids 46..49) and a synchronous Gray-code sweep driver; pmsdk has no native ArUco detector.";
                return false;
            }
            error = "Live synchronous Gray-code + validation crosshair sweep is not yet wired to PMSDKOakCalibrationCamera.";
            return false;
        }
    }

    /// <summary>Executes C1–C3 calibration and builds the C4 rig profile.</summary>
    public interface IPMTCalibrationRunner
    {
        bool RunCalibration(CalibrationInput input, out PMSDKRigProfile profile, out PMSDKValidationReport report, out string error);
    }

    /// <summary>Default C1–C4 runner backed by <c>PMSDKTableFrame</c>, <c>PMSDKTablePose</c>, and <c>PMSDKTableValidation</c>.</summary>
    public sealed class PMSDKTableCalibrationRunner : IPMTCalibrationRunner
    {
        public bool RunCalibration(CalibrationInput input, out PMSDKRigProfile profile, out PMSDKValidationReport report, out string error)
        {
            profile = null;
            report = null;
            if (input == null) { error = "Calibration input is null."; return false; }
            if (!PMSDKRigProfile.IsValidRigId(input.RigId)) { error = "Invalid rigId (expected lowercase alphanumeric/hyphen)."; return false; }

            PMSDKTableFrame frame;
            if (input.DepthMm != null && input.DepthMm.Length > 0)
            {
                if (!PMSDKTableFrame.TrySolveFromDepth(input.Markers, input.DepthMm, input.CameraPinhole, null, out frame, out error))
                    return false;
            }
            else
            {
                if (!PMSDKTableFrame.TrySolveFromMarkers(input.Markers, input.CameraPinhole, out frame, out error))
                    return false;
            }

            if (!PMSDKTablePose.TrySolve(input.GrayCodeCameraPx, input.GrayCodeProjectorPx, frame, input.CameraPinhole,
                input.ProjectorPinhole, null, out PMSDKTablePoseResult pose, out error))
            {
                return false;
            }

            if (input.ValidationTargets != null && input.ValidationTargets.Count > 0 &&
                input.ValidationCameraLandingPx != null && input.ValidationCameraLandingPx.Count == input.ValidationTargets.Count)
            {
                var measured = new List<PMSDKVec2d>(input.ValidationTargets.Count);
                for (int i = 0; i < input.ValidationTargets.Count; i++)
                {
                    if (PMSDKTableValidation.TryLandingOnTable(frame, input.ValidationCameraLandingPx[i], input.ValidationTargets[i].Z, out double tx, out double ty))
                        measured.Add(new PMSDKVec2d(tx, ty));
                    else
                        measured.Add(new PMSDKVec2d(double.NaN, double.NaN));
                }
                report = PMSDKTableValidation.Evaluate(
                    input.ValidationTargets, measured, pose.ProjTable, input.ProjectorPinhole,
                    input.ProjectorId, input.PlayWidthMm, input.PlayHeightMm,
                    input.ValidationMedianLimitMm, input.ValidationMaxLimitMm);
                if (!report.Pass)
                {
                    error = "C3 validation failed: " + report.Describe();
                    return false;
                }
            }

            profile = new PMSDKRigProfile
            {
                RigId = input.RigId,
                CreatedUtc = DateTime.UtcNow.ToString("o"),
                PlayWidthMm = input.PlayWidthMm,
                PlayHeightMm = input.PlayHeightMm,
                PlaneInCam = new[] { frame.PlaneNormalCam.X, frame.PlaneNormalCam.Y, frame.PlaneNormalCam.Z, frame.PlaneDistanceCamMm }
            };
            if (input.Markers != null)
            {
                foreach (var m in input.Markers)
                    profile.CornerMarkersMm.Add(new[] { m.TableMm.X, m.TableMm.Y });
            }
            profile.SetDefaultPlayArea();
            profile.AddCamera(input.CameraName, input.CameraSensor, input.CameraPinhole,
                input.CameraDistortionModel, input.CameraDistortion, frame);
            profile.AddProjector(input.ProjectorId, input.ProjectorModel, input.ProjectorPinhole, pose, report);

            error = "";
            return true;
        }
    }

    /// <summary>Result of a completed <see cref="PMTrackCalibrationWizard"/> run.</summary>
    public sealed class CalibrationWizardResult
    {
        public bool Success;
        public CalibrationWizardStep FinalStep;
        public string OutputPath = "";
        public string Error = "";
        public PMSDKRigProfile Profile;
        public PMSDKValidationReport ValidationReport;
    }

    /// <summary>
    /// Sequences table calibration across PMTrack and pmsdk (plan §6.1, BT-51):
    /// <c>release_device</c> (confirmed) → optional <see cref="ICalibrationCapture"/> → pmsdk C1–C4 →
    /// atomic export <c>rig_calibration.json</c> → <c>acquire_device</c> (confirmed) → <c>reload_rig</c>.
    /// Supports both non-blocking frame-ticked execution (<see cref="Begin"/> + <see cref="Tick"/>) and
    /// synchronous execution (<see cref="Run"/>).
    /// </summary>
    public sealed class PMTrackCalibrationWizard
    {
        private enum AsyncPhase
        {
            None,
            WaitingForRelease,
            Capturing,
            CalibratingAndExporting,
            WaitingForAcquire
        }

        private readonly IPMTTrackerControl _tracker;
        private readonly IPMTCalibrationRunner _runner;
        private readonly Action<string, PMSDKRigProfile> _exporter;
        private readonly ICalibrationCapture _capture;

        private AsyncPhase _phase = AsyncPhase.None;
        private CalibrationInput _pendingInput;
        private CalibrationInput _capturedInput;
        private PMSDKRigProfile _pendingProfile;
        private PMSDKValidationReport _pendingReport;
        private bool _deviceReleased;

        public CalibrationWizardStep CurrentStep { get; private set; } = CalibrationWizardStep.Idle;
        public string OperatorMessage { get; private set; } = "Ready to calibrate.";
        public string LastError { get; private set; } = "";
        public bool IsRunning => _phase != AsyncPhase.None;
        public CalibrationWizardResult LastResult { get; private set; }

        public event Action<CalibrationWizardStep, string> StepChanged;

        public PMTrackCalibrationWizard(
            IPMTTrackerControl tracker,
            IPMTCalibrationRunner runner = null,
            Action<string, PMSDKRigProfile> exporter = null,
            ICalibrationCapture capture = null)
        {
            _tracker = tracker ?? throw new ArgumentNullException(nameof(tracker));
            _runner = runner ?? new PMSDKTableCalibrationRunner();
            _exporter = exporter ?? PMSDKRigProfileExport.Write;
            _capture = capture;
        }

        /// <summary>
        /// Starts a non-blocking calibration run. Call <see cref="Tick"/> each frame until it returns false;
        /// inspect <see cref="LastResult"/> once finished.
        /// </summary>
        public bool Begin(CalibrationInput input)
        {
            LastResult = null;
            if (input == null || string.IsNullOrEmpty(input.OutputPath))
            {
                LastResult = Fail("Calibration input or OutputPath is missing.");
                return false;
            }

            LastError = "";
            _pendingInput = input;
            _capturedInput = input;
            _pendingProfile = null;
            _pendingReport = null;
            _deviceReleased = false;

            SetStep(CalibrationWizardStep.WaitingForCamera, "Waiting for PMTrack to release OAK camera...");
            if (_tracker is IPMTAsyncTrackerControl asyncTracker)
            {
                if (!asyncTracker.BeginRelease(out string relErr))
                {
                    LastResult = Fail("Could not release camera from PMTrack: " + relErr);
                    return false;
                }
                _phase = AsyncPhase.WaitingForRelease;
                return true;
            }

            if (!_tracker.ReleaseDevice(out string syncRelErr))
            {
                LastResult = Fail("Could not release camera from PMTrack: " + syncRelErr);
                return false;
            }
            _deviceReleased = true;
            AdvanceAfterRelease();
            return true;
        }

        /// <summary>
        /// Advances a non-blocking run by one frame without sleeping. Returns true while still running,
        /// false when <see cref="CalibrationWizardStep.Completed"/> or <see cref="CalibrationWizardStep.Failed"/>.
        /// </summary>
        public bool Tick()
        {
            if (_phase == AsyncPhase.None) return false;

            try
            {
                switch (_phase)
                {
                    case AsyncPhase.WaitingForRelease:
                    {
                        var asyncTracker = (IPMTAsyncTrackerControl)_tracker;
                        if (!asyncTracker.PollRelease(out bool ready, out string relErr))
                        {
                            LastResult = Fail("Could not release camera from PMTrack: " + relErr);
                            return false;
                        }
                        if (!ready) return true;
                        _deviceReleased = true;
                        AdvanceAfterRelease();
                        return _phase != AsyncPhase.None;
                    }

                    case AsyncPhase.Capturing:
                    {
                        if (!_capture.Capture(_pendingInput, out _capturedInput, out string capErr))
                        {
                            LastResult = Fail("Capture failed: " + capErr, reacquire: true);
                            return false;
                        }
                        _phase = AsyncPhase.CalibratingAndExporting;
                        SetStep(CalibrationWizardStep.Calibrating, "Running table calibration (C1–C3)...");
                        return true;
                    }

                    case AsyncPhase.CalibratingAndExporting:
                    {
                        if (!_runner.RunCalibration(_capturedInput, out _pendingProfile, out _pendingReport, out string calErr))
                        {
                            LastResult = Fail("Calibration failed: " + calErr, reacquire: true);
                            return false;
                        }

                        string validationMsg = PMSDKRigProfileExport.Validate(_pendingProfile);
                        if (!string.IsNullOrEmpty(validationMsg))
                        {
                            LastResult = Fail("Generated rig profile is invalid: " + validationMsg, reacquire: true);
                            return false;
                        }

                        SetStep(CalibrationWizardStep.ExportingRig, $"Exporting rig_calibration.json to {_capturedInput.OutputPath}...");
                        _exporter(_capturedInput.OutputPath, _pendingProfile);

                        SetStep(CalibrationWizardStep.ReloadingRig, "Waiting for PMTrack to re-acquire camera...");
                        if (_tracker is IPMTAsyncTrackerControl asyncTracker)
                        {
                            if (!asyncTracker.BeginAcquire(out string acqErr))
                            {
                                LastResult = Fail("Failed to re-acquire camera in PMTrack: " + acqErr);
                                return false;
                            }
                            _phase = AsyncPhase.WaitingForAcquire;
                            return true;
                        }

                        if (!_tracker.AcquireDevice(out string syncAcqErr))
                        {
                            LastResult = Fail("Failed to re-acquire camera in PMTrack: " + syncAcqErr);
                            return false;
                        }
                        _deviceReleased = false;
                        return FinishReload();
                    }

                    case AsyncPhase.WaitingForAcquire:
                    {
                        var asyncTracker = (IPMTAsyncTrackerControl)_tracker;
                        if (!asyncTracker.PollAcquire(out bool ready, out string acqErr))
                        {
                            LastResult = Fail("Failed to re-acquire camera in PMTrack: " + acqErr);
                            return false;
                        }
                        if (!ready) return true;
                        _deviceReleased = false;
                        return FinishReload();
                    }
                }
            }
            catch (Exception ex)
            {
                LastResult = Fail("Unexpected calibration error: " + ex.Message, reacquire: _deviceReleased);
                return false;
            }

            return false;
        }

        private void AdvanceAfterRelease()
        {
            if (_capture != null)
            {
                _phase = AsyncPhase.Capturing;
                SetStep(CalibrationWizardStep.Capturing, "Capturing table depth, markers, and Gray-code correspondences...");
            }
            else
            {
                _phase = AsyncPhase.CalibratingAndExporting;
                SetStep(CalibrationWizardStep.Calibrating, "Running table calibration (C1–C3)...");
            }
        }

        private bool FinishReload()
        {
            if (!_tracker.ReloadRig(out string reloadErr))
            {
                LastResult = Fail("Rig exported, but PMTrack failed to reload rig: " + reloadErr);
                return false;
            }

            _phase = AsyncPhase.None;
            SetStep(CalibrationWizardStep.Completed, "Calibration complete. PMTrack is running with the updated rig.");
            LastResult = new CalibrationWizardResult
            {
                Success = true,
                FinalStep = CalibrationWizardStep.Completed,
                OutputPath = _capturedInput.OutputPath,
                Profile = _pendingProfile,
                ValidationReport = _pendingReport
            };
            return false;
        }

        /// <summary>Synchronous convenience wrapper (for non-UI callers and CLI tools).</summary>
        public CalibrationWizardResult Run(CalibrationInput input)
        {
            if (input == null || string.IsNullOrEmpty(input.OutputPath))
                return Fail("Calibration input or OutputPath is missing.");

            LastError = "";
            SetStep(CalibrationWizardStep.ReleasingDevice, "Releasing OAK camera from PMTrack...");
            if (!_tracker.ReleaseDevice(out string relErr))
                return Fail("Could not release camera from PMTrack: " + relErr);

            bool deviceReleased = true;
            PMSDKRigProfile profile;
            PMSDKValidationReport report;
            try
            {
                CalibrationInput effectiveInput = input;
                if (_capture != null)
                {
                    SetStep(CalibrationWizardStep.Capturing, "Capturing table depth, markers, and Gray-code correspondences...");
                    if (!_capture.Capture(input, out effectiveInput, out string capErr))
                        return Fail("Capture failed: " + capErr, reacquire: true);
                }

                SetStep(CalibrationWizardStep.Calibrating, "Running table calibration (C1–C3)...");
                if (!_runner.RunCalibration(effectiveInput, out profile, out report, out string calErr))
                    return Fail("Calibration failed: " + calErr, reacquire: true);

                string validationMsg = PMSDKRigProfileExport.Validate(profile);
                if (!string.IsNullOrEmpty(validationMsg))
                    return Fail("Generated rig profile is invalid: " + validationMsg, reacquire: true);

                SetStep(CalibrationWizardStep.ExportingRig, $"Exporting rig_calibration.json to {effectiveInput.OutputPath}...");
                _exporter(effectiveInput.OutputPath, profile);

                SetStep(CalibrationWizardStep.ReloadingRig, "Re-acquiring camera and reloading rig profile in PMTrack...");
                if (!_tracker.AcquireDevice(out string acqErr))
                    return Fail("Failed to re-acquire camera in PMTrack: " + acqErr);
                deviceReleased = false;

                if (!_tracker.ReloadRig(out string reloadErr))
                    return Fail("Rig exported, but PMTrack failed to reload rig: " + reloadErr);

                SetStep(CalibrationWizardStep.Completed, "Calibration complete. PMTrack is running with the updated rig.");
                var ok = new CalibrationWizardResult
                {
                    Success = true,
                    FinalStep = CalibrationWizardStep.Completed,
                    OutputPath = effectiveInput.OutputPath,
                    Profile = profile,
                    ValidationReport = report
                };
                LastResult = ok;
                return ok;
            }
            catch (Exception ex)
            {
                return Fail("Unexpected calibration error: " + ex.Message, reacquire: deviceReleased);
            }
        }

        private CalibrationWizardResult Fail(string message, bool reacquire = false)
        {
            // A failure inside the frame-ticked flow must not block Unity's main thread: there the camera is
            // handed back with BeginAcquire (command sent, not waited for). Run() keeps the confirmed, blocking re-acquire.
            bool fromTick = _phase != AsyncPhase.None;
            _phase = AsyncPhase.None;
            if (reacquire)
            {
                string acqErr;
                bool ok = fromTick && _tracker is IPMTAsyncTrackerControl asyncTracker
                    ? asyncTracker.BeginAcquire(out acqErr)
                    : _tracker.AcquireDevice(out acqErr);
                if (!ok && !string.IsNullOrEmpty(acqErr))
                    message += " (Also failed to re-acquire device: " + acqErr + ")";
            }
            LastError = message;
            SetStep(CalibrationWizardStep.Failed, message);
            var res = new CalibrationWizardResult
            {
                Success = false,
                FinalStep = CalibrationWizardStep.Failed,
                Error = message
            };
            LastResult = res;
            return res;
        }

        private void SetStep(CalibrationWizardStep step, string message)
        {
            CurrentStep = step;
            OperatorMessage = message;
            StepChanged?.Invoke(step, message);
        }
    }
}
