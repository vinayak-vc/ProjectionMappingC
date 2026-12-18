using System;
using System.Collections.Generic;
using System.IO;
using NUnit.Framework;
using vxpmsdk.Components;

namespace ViitorX.PMTrack.Tests
{
    public class PMTrackCalibrationWizardTests
    {
        private sealed class FakeTrackerControl : IPMTTrackerControl
        {
            public readonly List<string> Calls = new List<string>();
            public bool FailRelease;
            public bool FailAcquire;
            public bool FailReload;

            public bool ReleaseDevice(out string error)
            {
                Calls.Add("release_device");
                if (FailRelease) { error = "release denied"; return false; }
                error = "";
                return true;
            }

            public bool AcquireDevice(out string error)
            {
                Calls.Add("acquire_device");
                if (FailAcquire) { error = "acquire failed"; return false; }
                error = "";
                return true;
            }

            public bool ReloadRig(out string error)
            {
                Calls.Add("reload_rig");
                if (FailReload) { error = "reload failed"; return false; }
                error = "";
                return true;
            }
        }

        private sealed class FakeCalibrationRunner : IPMTCalibrationRunner
        {
            public bool FailCalibration;
            public bool ReturnInvalidProfile;

            public bool RunCalibration(CalibrationInput input, out PMSDKRigProfile profile, out PMSDKValidationReport report, out string error)
            {
                report = new PMSDKValidationReport { Pass = true, MedianMm = 0.8, MaxMm = 1.5, Verdict = "PASS" };
                if (FailCalibration)
                {
                    profile = null;
                    error = "insufficient correspondences";
                    return false;
                }

                profile = new PMSDKRigProfile
                {
                    RigId = ReturnInvalidProfile ? "INVALID ID!" : input.RigId,
                    CreatedUtc = "2026-12-18T00:00:00Z",
                    PlayWidthMm = input.PlayWidthMm,
                    PlayHeightMm = input.PlayHeightMm
                };
                profile.SetDefaultPlayArea();
                profile.Cameras.Add(new PMSDKRigCamera
                {
                    Name = "CAM_A",
                    Width = 1280,
                    Height = 800,
                    K = new double[] { 600, 0, 640, 0, 600, 400, 0, 0, 1 },
                    Model = "pinhole",
                    TCamTable = new double[] { 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, -1, 1200, 0, 0, 0, 1 }
                });
                profile.Projectors.Add(new PMSDKRigProjector
                {
                    Id = "P1",
                    Width = 1920,
                    Height = 1080,
                    K = new double[] { 900, 0, 960, 0, 900, 1100, 0, 0, 1 },
                    TProjTable = new double[] { 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, -1, 1350, 0, 0, 0, 1 },
                    Validation = PMSDKRigValidation.From(report)
                });
                error = "";
                return true;
            }
        }

        [Test]
        public void Run_Success_SequencesReleaseCalibrateExportAcquireReload()
        {
            var tracker = new FakeTrackerControl();
            var runner = new FakeCalibrationRunner();
            string tempDir = Path.Combine(Path.GetTempPath(), "pmtrack_wiz_" + Guid.NewGuid().ToString("N"));
            string outPath = Path.Combine(tempDir, "rig_calibration.json");

            try
            {
                var steps = new List<CalibrationWizardStep>();
                var messages = new List<string>();
                var wizard = new PMTrackCalibrationWizard(tracker, runner);
                wizard.StepChanged += (s, m) => { steps.Add(s); messages.Add(m); };

                CalibrationWizardResult res = wizard.Run(new CalibrationInput { OutputPath = outPath });

                Assert.IsTrue(res.Success, res.Error);
                Assert.AreEqual(CalibrationWizardStep.Completed, res.FinalStep);
                Assert.IsTrue(File.Exists(outPath), "rig_calibration.json exported");

                CollectionAssert.AreEqual(
                    new[] { "release_device", "acquire_device", "reload_rig" },
                    tracker.Calls);
                CollectionAssert.AreEqual(
                    new[]
                    {
                        CalibrationWizardStep.ReleasingDevice,
                        CalibrationWizardStep.Calibrating,
                        CalibrationWizardStep.ExportingRig,
                        CalibrationWizardStep.ReloadingRig,
                        CalibrationWizardStep.Completed
                    },
                    steps);
                Assert.IsTrue(messages.TrueForAll(m => !string.IsNullOrWhiteSpace(m)));

                PMSDKRigProfile reloaded = PMSDKRigProfileExport.Load(outPath);
                Assert.AreEqual("pooltable-8ft", reloaded.RigId);
            }
            finally
            {
                if (Directory.Exists(tempDir)) Directory.Delete(tempDir, true);
            }
        }

        [Test]
        public void Run_CalibrationFails_ReacquiresDeviceAndStopsBeforeExport()
        {
            var tracker = new FakeTrackerControl();
            var runner = new FakeCalibrationRunner { FailCalibration = true };
            string outPath = Path.Combine(Path.GetTempPath(), "pmtrack_wiz_fail_" + Guid.NewGuid().ToString("N") + ".json");

            var wizard = new PMTrackCalibrationWizard(tracker, runner);
            CalibrationWizardResult res = wizard.Run(new CalibrationInput { OutputPath = outPath });

            Assert.IsFalse(res.Success);
            Assert.AreEqual(CalibrationWizardStep.Failed, res.FinalStep);
            Assert.IsFalse(File.Exists(outPath));
            CollectionAssert.AreEqual(new[] { "release_device", "acquire_device" }, tracker.Calls);
            StringAssert.Contains("insufficient correspondences", res.Error);
        }

        [Test]
        public void Run_ReleaseFails_DoesNotCalibrateOrExport()
        {
            var tracker = new FakeTrackerControl { FailRelease = true };
            var runner = new FakeCalibrationRunner();
            var wizard = new PMTrackCalibrationWizard(tracker, runner);

            CalibrationWizardResult res = wizard.Run(new CalibrationInput { OutputPath = "unused.json" });

            Assert.IsFalse(res.Success);
            Assert.AreEqual(CalibrationWizardStep.Failed, res.FinalStep);
            CollectionAssert.AreEqual(new[] { "release_device" }, tracker.Calls);
        }

        [Test]
        public void Run_ReloadFails_ReportsFailureAfterExportAndAcquire()
        {
            var tracker = new FakeTrackerControl { FailReload = true };
            var runner = new FakeCalibrationRunner();
            string tempDir = Path.Combine(Path.GetTempPath(), "pmtrack_wiz_reload_" + Guid.NewGuid().ToString("N"));
            string outPath = Path.Combine(tempDir, "rig_calibration.json");

            try
            {
                var wizard = new PMTrackCalibrationWizard(tracker, runner);
                CalibrationWizardResult res = wizard.Run(new CalibrationInput { OutputPath = outPath });

                Assert.IsFalse(res.Success);
                Assert.AreEqual(CalibrationWizardStep.Failed, res.FinalStep);
                Assert.IsTrue(File.Exists(outPath));
                CollectionAssert.AreEqual(new[] { "release_device", "acquire_device", "reload_rig" }, tracker.Calls);
            }
            finally
            {
                if (Directory.Exists(tempDir)) Directory.Delete(tempDir, true);
            }
        }

        [Test]
        public void OscTrackerControl_SendsExpectedCommands()
        {
            var sent = new List<string>();
            var ctrl = new OscTrackerControl(cmd => { sent.Add(cmd); return true; });

            Assert.IsTrue(ctrl.ReleaseDevice(out _));
            Assert.IsTrue(ctrl.AcquireDevice(out _));
            Assert.IsTrue(ctrl.ReloadRig(out _));
            CollectionAssert.AreEqual(new[] { "release_device", "acquire_device", "reload_rig" }, sent);
        }
    }
}
