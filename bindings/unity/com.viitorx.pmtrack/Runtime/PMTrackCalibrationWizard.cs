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
        Failed = 6
    }

    /// <summary>Control surface for releasing/re-acquiring the camera and reloading the rig profile in PMTrack.</summary>
    public interface IPMTTrackerControl
    {
        bool ReleaseDevice(out string error);
        bool AcquireDevice(out string error);
        bool ReloadRig(out string error);
    }

    /// <summary>
    /// Adapter for OSC-backed trackers: sends <c>release_device</c>, <c>acquire_device</c>, and <c>reload_rig</c>
    /// via a command sender delegate (e.g. <c>PMTrackOscSource.SendCommand</c>), and confirms device state
    /// transitions via <paramref name="getState"/> before returning so the OAK camera is never opened by two owners.
    /// </summary>
    public sealed class OscTrackerControl : IPMTTrackerControl
    {
        public const double DefaultConfirmTimeoutSeconds = 5.0;

        private readonly Func<string, bool> _sendCommand;
        private readonly Func<string> _getLastError;
        private readonly Func<TrackingState> _getState;
        private readonly Func<double> _clockSeconds;
        private readonly double _timeoutSeconds;
        private readonly bool _isReplayOrSynthetic;
        private readonly int _pollSleepMs;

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

        public bool ReleaseDevice(out string error)
        {
            if (!Send("release_device", out error)) return false;
            if (_getState == null) return true;
            return WaitForState(
                TrackingState.Stopped,
                $"Timed out after {_timeoutSeconds:0.0} s waiting for PMTrack to release the camera (deviceState != Stopped).",
                out error);
        }

        public bool AcquireDevice(out string error)
        {
            if (!Send("acquire_device", out error)) return false;
            if (_getState == null || _isReplayOrSynthetic) return true;
            return WaitForState(
                TrackingState.Tracking,
                $"Timed out after {_timeoutSeconds:0.0} s waiting for PMTrack to re-acquire the camera (deviceState != Tracking).",
                out error);
        }

        public bool ReloadRig(out string error) => Send("reload_rig", out error);

        private bool WaitForState(TrackingState expected, string timeoutMessage, out string error)
        {
            double deadline = _clockSeconds() + _timeoutSeconds;
            while (true)
            {
                if (_getState() == expected)
                {
                    error = "";
                    return true;
                }
                if (_clockSeconds() >= deadline)
                {
                    error = timeoutMessage;
                    return false;
                }
                if (_pollSleepMs > 0) Thread.Sleep(_pollSleepMs);
            }
        }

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
    public sealed class InProcessTrackerControl : IPMTTrackerControl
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
    /// coroutine-driven in <c>PMSDKCalibrationManager</c>. Until those are wired to a synchronous capture session,
    /// <see cref="Capture"/> returns false with the missing requirements.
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

            // C1: table frame (depth + markers, or markers-only fallback when depth is omitted)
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

            // C2: projector pose with fixed lens
            if (!PMSDKTablePose.TrySolve(input.GrayCodeCameraPx, input.GrayCodeProjectorPx, frame, input.CameraPinhole,
                input.ProjectorPinhole, null, out PMSDKTablePoseResult pose, out error))
            {
                return false;
            }

            // C3: validation (crosshairs)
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

            // C4: build rig profile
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

    /// <summary>Result of a completed <see cref="PMTrackCalibrationWizard.Run"/> invocation.</summary>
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
    /// Guarantees <c>acquire_device</c> is attempted if capture, calibration, or export fails after <c>release_device</c>.
    /// </summary>
    public sealed class PMTrackCalibrationWizard
    {
        private readonly IPMTTrackerControl _tracker;
        private readonly IPMTCalibrationRunner _runner;
        private readonly Action<string, PMSDKRigProfile> _exporter;
        private readonly ICalibrationCapture _capture;

        public CalibrationWizardStep CurrentStep { get; private set; } = CalibrationWizardStep.Idle;
        public string OperatorMessage { get; private set; } = "Ready to calibrate.";
        public string LastError { get; private set; } = "";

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
                    SetStep(CalibrationWizardStep.Calibrating, "Capturing table depth, markers, and Gray-code correspondences...");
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
                return new CalibrationWizardResult
                {
                    Success = true,
                    FinalStep = CalibrationWizardStep.Completed,
                    OutputPath = effectiveInput.OutputPath,
                    Profile = profile,
                    ValidationReport = report
                };
            }
            catch (Exception ex)
            {
                return Fail("Unexpected calibration error: " + ex.Message, reacquire: deviceReleased);
            }
        }

        private CalibrationWizardResult Fail(string message, bool reacquire = false)
        {
            if (reacquire)
            {
                if (!_tracker.AcquireDevice(out string acqErr) && !string.IsNullOrEmpty(acqErr))
                    message += " (Also failed to re-acquire device: " + acqErr + ")";
            }
            LastError = message;
            SetStep(CalibrationWizardStep.Failed, message);
            return new CalibrationWizardResult
            {
                Success = false,
                FinalStep = CalibrationWizardStep.Failed,
                Error = message
            };
        }

        private void SetStep(CalibrationWizardStep step, string message)
        {
            CurrentStep = step;
            OperatorMessage = message;
            StepChanged?.Invoke(step, message);
        }
    }
}
