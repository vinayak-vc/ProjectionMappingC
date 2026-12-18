using System;
using System.Collections.Generic;
using System.IO;
using NUnit.Framework;
using UnityEngine;
using Random = System.Random;
using vxpmsdk.Components;

namespace vxpmsdk.Tests
{
    /// <summary>
    /// C1-C4 (table frame, projector pose on the table, validation, rig profile export) proven on a synthetic rig
    /// mirroring PMArtGen sim-pooltable-8ft. Hardware acceptance is pending; these tests prove the maths and the
    /// conventions (T_a_b = a -> b, table frame mm +Z up, OpenCV camera/projector frames, y-down pixels).
    /// </summary>
    public sealed class PMSDKTableCalibrationTests
    {
        private static void Metric(string text)
        {
            Debug.Log("[CALIB-METRIC] " + text);
        }

        private static PMSDKTableFrame SolveC1(PMSDKSyntheticRig rig, double markerNoise, double depthScale, double depthNoise, int seed)
        {
            PMSDKTableFrame frame;
            string error;
            PMSDKTableFrame.Options options = new PMSDKTableFrame.Options { PlaneThresholdMm = 10.0 };
            Assert.IsTrue(PMSDKTableFrame.TrySolveFromDepth(rig.Markers(markerNoise, seed), rig.Depth(depthScale, depthNoise, seed + 1), rig.Camera, options,
                out frame, out error), error);
            return frame;
        }

        // ------------------------------------------------------------------ maths helpers

        [Test]
        public void Math_HornRecoversRotation_AndNearestRotationProjects()
        {
            PMSDKRigPose truth = new PMSDKRigPose { R = PMSDKRigPose.ExpSo3(0.3, -0.7, 1.1), T = new PMSDKVec3d(10, -20, 30) };
            List<PMSDKVec3d> a = new List<PMSDKVec3d>();
            List<PMSDKVec3d> b = new List<PMSDKVec3d>();
            Random r = new Random(1);
            for (int i = 0; i < 20; i++) {
                PMSDKVec3d p = new PMSDKVec3d(r.NextDouble() * 100, r.NextDouble() * 100, r.NextDouble() * 100);
                a.Add(p);
                b.Add(truth.Apply(p));
            }
            PMSDKRigPose fit = PMSDKLinAlg.AbsoluteOrientation(a, b);
            Assert.Less(PMSDKRigPose.RotationDifferenceDeg(truth, fit), 1e-6);
            Assert.Less(PMSDKRigPose.TranslationDifferenceMm(truth, fit), 1e-6);
            double[] noisy = (double[])truth.R.Clone();
            noisy[0] += 0.01;
            noisy[5] -= 0.01;
            double[] near = PMSDKLinAlg.NearestRotation(noisy);
            PMSDKRigPose rotation = new PMSDKRigPose { R = near };
            Assert.Less(PMSDKRigPose.RotationDifferenceDeg(truth, rotation), 1.0);
            double det = near[0] * (near[4] * near[8] - near[5] * near[7]) - near[1] * (near[3] * near[8] - near[5] * near[6]) + near[2] * (near[3] * near[7] - near[4] * near[6]);
            Assert.AreEqual(1.0, det, 1e-9);
        }

        [Test]
        public void Math_PoseInverseAndMultiply()
        {
            PMSDKRigPose t = new PMSDKRigPose { R = PMSDKRigPose.ExpSo3(0.2, 0.4, -0.6), T = new PMSDKVec3d(5, 6, 7) };
            PMSDKRigPose id = PMSDKRigPose.Multiply(t, t.Inverse());
            Assert.Less(PMSDKRigPose.RotationDifferenceDeg(id, PMSDKRigPose.Identity()), 1e-6);
            Assert.Less(id.T.Length, 1e-9);
            PMSDKVec3d p = new PMSDKVec3d(1, 2, 3);
            PMSDKVec3d q = t.Inverse().Apply(t.Apply(p));
            Assert.Less((q - p).Length, 1e-9);
        }

        [Test]
        public void Convention_RasterIsYUp_PixelIsYDown()
        {
            PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
            PMSDKPinhole projector = rig.Projector;
            PMSDKVec2d px = projector.RasterToPixel(0.25, 0.75);
            Assert.AreEqual(480.0, px.X, 1e-9);
            Assert.AreEqual(270.0, px.Y, 1e-9, "raster y 0.75 (3/4 up) is the pixel row 1/4 from the top");
            double rx, ry;
            projector.PixelToRaster(px, out rx, out ry);
            Assert.AreEqual(0.25, rx, 1e-12);
            Assert.AreEqual(0.75, ry, 1e-12);
            PMSDKVec2d a = rig.ProjectorPixel(0, 0, 0);
            PMSDKVec2d b = rig.ProjectorPixel(0, 300, 0);
            Assert.Less(b.Y, a.Y, "table +Y moves up in the projector image (smaller row)");
            Assert.AreEqual(a.X, b.X, 1e-9);
            Assert.Greater(rig.ProjectorPixel(300, 0, 0).X, a.X, "table +X is to the right in the projector image");
            Assert.AreEqual(960.0, a.X, 1e-9);
            Assert.AreEqual(1123.2 - 901.0 * 680.0 / 1350.0, a.Y, 1e-9, "the table centre is 680 mm towards +Y(proj up) of the lens axis: above the principal row");
        }

        // ------------------------------------------------------------------ C1

        [Test]
        public void C1_Noiseless_ExactDespiteWrongDepthScale()
        {
            PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
            PMSDKTableFrame frame = SolveC1(rig, 0.0, 1.03, 0.0, 10);
            double mm = PMSDKRigPose.TranslationDifferenceMm(frame.CamTable, rig.CamTable);
            double deg = PMSDKRigPose.RotationDifferenceDeg(frame.CamTable, rig.CamTable);
            Metric("C1 noiseless depth x1.03: translation " + mm.ToString("0.0000") + " mm, rotation " + deg.ToString("0.0000") + " deg, scale correction " +
                   frame.DepthScaleCorrection.ToString("0.00000") + ", plane RMS " + frame.PlaneRmsMm.ToString("0.000") + " mm, max marker residual " +
                   frame.MaxMarkerResidualMm.ToString("0.0000") + " mm");
            Assert.Less(mm, 0.05);
            Assert.Less(deg, 0.01);
            Assert.AreEqual(1.0 / 1.03, frame.DepthScaleCorrection, 2e-4, "metric scale comes from the marker distances, undoing the depth error");
            Assert.Less(frame.MaxMarkerResidualMm, 0.05);
            Assert.Less(frame.MaxPairDistanceErrorMm, 0.05);
            Assert.Less(frame.PlaneRmsMm, 0.6, "a pure scale error leaves the plane flat (only the rounding to whole mm remains)");
            Assert.Greater(frame.TableCam.T.Z, 0.0, "the camera is above the table (+Z up)");
        }

        [Test]
        public void C1_Noisy_Within1mmAnd0p1deg()
        {
            double worstMm = 0.0, worstDeg = 0.0;
            for (int seed = 100; seed < 110; seed++) {
                PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
                PMSDKTableFrame frame = SolveC1(rig, 0.3, 1.03, 2.0, seed);
                worstMm = Math.Max(worstMm, PMSDKRigPose.TranslationDifferenceMm(frame.CamTable, rig.CamTable));
                worstDeg = Math.Max(worstDeg, PMSDKRigPose.RotationDifferenceDeg(frame.CamTable, rig.CamTable));
            }
            Metric("C1 noisy (0.3 px markers, 2 mm depth noise, depth x1.03), worst of 10 seeds: translation " + worstMm.ToString("0.000") + " mm, rotation " +
                   worstDeg.ToString("0.0000") + " deg");
            Assert.Less(worstMm, 1.0);
            Assert.Less(worstDeg, 0.1);
        }

        [Test]
        public void C1_MarkersOnly_AgreesWithTruth()
        {
            PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
            PMSDKTableFrame frame = rig.TruthFrame();
            Assert.Less(PMSDKRigPose.TranslationDifferenceMm(frame.CamTable, rig.CamTable), 1e-6);
            Assert.Less(PMSDKRigPose.RotationDifferenceDeg(frame.CamTable, rig.CamTable), 1e-6);
            PMSDKTableFrame noisy;
            string error;
            Assert.IsTrue(PMSDKTableFrame.TrySolveFromMarkers(rig.Markers(0.3, 5), rig.Camera, out noisy, out error), error);
            Metric("C1 markers-only 0.3 px: translation " + PMSDKRigPose.TranslationDifferenceMm(noisy.CamTable, rig.CamTable).ToString("0.000") + " mm, rotation " +
                   PMSDKRigPose.RotationDifferenceDeg(noisy.CamTable, rig.CamTable).ToString("0.0000") + " deg");
            Assert.Less(PMSDKRigPose.TranslationDifferenceMm(noisy.CamTable, rig.CamTable), 3.0);
        }

        [Test]
        public void C1_MeasuredDistancesDriveTheScale_NotTheDepth()
        {
            PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
            List<PMSDKTableMarker> markers = rig.Markers(0.0, 1);
            for (int i = 0; i < markers.Count; i++) {
                PMSDKTableMarker m = markers[i];
                m.TableMm = new PMSDKVec2d(m.TableMm.X * 1.02, m.TableMm.Y * 1.02);
                markers[i] = m;
            }
            PMSDKTableFrame frame;
            string error;
            Assert.IsTrue(PMSDKTableFrame.TrySolveFromDepth(markers, rig.Depth(1.0, 0.0, 3), rig.Camera, null, out frame, out error), error);
            Assert.AreEqual(1.02, frame.DepthScaleCorrection, 2e-3);
            Assert.AreEqual(1200.0 * 1.02, frame.TableCam.T.Z, 3.0);
        }

        [Test]
        public void C1_MirroredMarkerOrder_IsRefused()
        {
            PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
            List<PMSDKTableMarker> markers = rig.Markers(0.0, 1);
            for (int i = 0; i < markers.Count; i++) {
                PMSDKTableMarker m = markers[i];
                m.TableMm = new PMSDKVec2d(m.TableMm.X, -m.TableMm.Y);
                markers[i] = m;
            }
            PMSDKTableFrame frame;
            string error;
            Assert.IsFalse(PMSDKTableFrame.TrySolveFromDepth(markers, rig.Depth(1.0, 0.0, 3), rig.Camera, null, out frame, out error));
            StringAssert.Contains("mirrored", error);
        }

        [Test]
        public void C1_Rejects_TooFewOrCollinearOrDuplicateMarkers()
        {
            PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
            PMSDKTableFrame frame;
            string error;
            List<PMSDKTableMarker> two = rig.Markers(0.0, 1).GetRange(0, 2);
            Assert.IsFalse(PMSDKTableFrame.TrySolveFromMarkers(two, rig.Camera, out frame, out error));
            List<PMSDKTableMarker> dup = rig.Markers(0.0, 1);
            PMSDKTableMarker d = dup[1];
            d.Id = dup[0].Id;
            dup[1] = d;
            Assert.IsFalse(PMSDKTableFrame.TrySolveFromMarkers(dup, rig.Camera, out frame, out error));
            List<PMSDKTableMarker> line = rig.Markers(0.0, 1);
            for (int i = 0; i < line.Count; i++) {
                PMSDKTableMarker m = line[i];
                m.TableMm = new PMSDKVec2d(m.TableMm.X, 0.0);
                line[i] = m;
            }
            Assert.IsFalse(PMSDKTableFrame.TrySolveFromMarkers(line, rig.Camera, out frame, out error));
        }

        [Test]
        public void C1_PlaneFit_IgnoresObjectsOnTheTable()
        {
            PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
            List<PMSDKVec3d> points = PMSDKTableFrame.PointsFromDepth(rig.Depth(1.0, 1.0, 4), rig.Camera, new PMSDKTableFrame.Options { DepthStride = 4 });
            int plane = points.Count;
            Random r = new Random(2);
            for (int i = 0; i < plane / 5; i++) {
                PMSDKVec3d p = points[r.Next(plane)];
                points.Add(new PMSDKVec3d(p.X, p.Y, p.Z - 80.0 - 60.0 * r.NextDouble()));
            }
            PMSDKVec3d normal;
            double d, rms;
            int inliers;
            string error;
            Assert.IsTrue(PMSDKTableFrame.TryFitPlane(points, new PMSDKTableFrame.Options { PlaneThresholdMm = 6.0 }, out normal, out d, out rms, out inliers, out error), error);
            PMSDKVec3d trueNormal = rig.CamTable.Rotate(new PMSDKVec3d(0, 0, 1));
            Assert.Less(Math.Acos(Math.Min(1.0, PMSDKVec3d.Dot(normal, trueNormal))) * 180.0 / Math.PI, 0.1);
            Assert.AreEqual(1200.0, d, 1.0);
            Assert.Less(rms, 2.0);
        }

        // ------------------------------------------------------------------ C2

        private PMSDKTablePoseResult SolveC2(PMSDKSyntheticRig rig, PMSDKTableFrame frame, double noise, double outliers, int seed)
        {
            List<PMSDKVec2d> cam, proj;
            rig.Correspondences(10, noise, outliers, seed, out cam, out proj);
            Assert.Greater(cam.Count, 2000, "enough correspondences on the table");
            PMSDKTablePoseResult result;
            string error;
            Assert.IsTrue(PMSDKTablePose.TrySolve(cam, proj, frame, rig.Camera, rig.Projector, null, out result, out error), error);
            return result;
        }

        [Test]
        public void C2_Noiseless_ExactPose()
        {
            PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
            PMSDKTablePoseResult result = SolveC2(rig, rig.TruthFrame(), 0.0, 0.0, 1);
            double mm = PMSDKRigPose.TranslationDifferenceMm(result.ProjTable, rig.ProjTable);
            double deg = PMSDKRigPose.RotationDifferenceDeg(result.ProjTable, rig.ProjTable);
            Metric("C2 noiseless: translation " + mm.ToString("0.00000") + " mm, rotation " + deg.ToString("0.00000") + " deg, reprojection " + result.ReprojRmsPx.ToString("0.00000") +
                   " px, inliers " + result.InlierRatio.ToString("0.000") + " (" + result.Used + " points)");
            Assert.Less(mm, 0.01);
            Assert.Less(deg, 0.001);
            Assert.Less(result.ReprojRmsPx, 0.05);
            Assert.AreEqual(1.0, result.InlierRatio, 1e-9);
        }

        [Test]
        public void C2_NoisyWithOutliers_Within2mmAnd0p1deg()
        {
            double worstMm = 0.0, worstDeg = 0.0, worstRms = 0.0, worstRmsAxis = 0.0, minInliers = 1.0;
            for (int seed = 200; seed < 206; seed++) {
                PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
                PMSDKTablePoseResult result = SolveC2(rig, rig.TruthFrame(), 0.3, 0.01, seed);
                worstMm = Math.Max(worstMm, PMSDKRigPose.TranslationDifferenceMm(result.ProjTable, rig.ProjTable));
                worstDeg = Math.Max(worstDeg, PMSDKRigPose.RotationDifferenceDeg(result.ProjTable, rig.ProjTable));
                worstRms = Math.Max(worstRms, result.ReprojRmsPx);
                worstRmsAxis = Math.Max(worstRmsAxis, result.ReprojRmsPerAxisPx);
                minInliers = Math.Min(minInliers, result.InlierRatio);
            }
            Metric("C2 noisy (0.3 px camera noise, 1 % outliers), worst of 6 seeds: translation " + worstMm.ToString("0.000") + " mm, rotation " + worstDeg.ToString("0.0000") +
                   " deg, reprojection RMS " + worstRms.ToString("0.000") + " px (2D) / " + worstRmsAxis.ToString("0.000") + " px (per axis), min inlier ratio " + minInliers.ToString("0.000"));
            Assert.Less(worstMm, 2.0);
            Assert.Less(worstDeg, 0.1);
            // 0.3 px camera noise is ~0.42 px per axis in the projector image, so the 2D RMS is ~0.6 px: the 0.5 px target is per axis.
            Assert.Less(worstRmsAxis, 0.5);
            Assert.Less(worstRms, 0.7);
            Assert.Greater(minInliers, 0.97);
        }

        [Test]
        public void C2_FullChain_NoisyC1ThenC2()
        {
            PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
            PMSDKTableFrame frame = SolveC1(rig, 0.3, 1.03, 2.0, 300);
            PMSDKTablePoseResult result = SolveC2(rig, frame, 0.3, 0.01, 301);
            double mm = PMSDKRigPose.TranslationDifferenceMm(result.ProjTable, rig.ProjTable);
            double deg = PMSDKRigPose.RotationDifferenceDeg(result.ProjTable, rig.ProjTable);
            Metric("C1+C2 chained with noise: projector translation " + mm.ToString("0.000") + " mm, rotation " + deg.ToString("0.0000") + " deg");
            Assert.Less(mm, 3.0);
            Assert.Less(deg, 0.15);
        }

        [Test]
        public void C2_GrayCodeQuantisation_SkipFineBits()
        {
            PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
            int w = rig.Camera.Width, h = rig.Camera.Height;
            PMSDKGrayCodeDecode.Correspondence[] decoded = new PMSDKGrayCodeDecode.Correspondence[w * h];
            byte[] white = new byte[w * h];
            byte[] black = new byte[w * h];
            for (int y = 0; y < h; y++) {
                for (int x = 0; x < w; x++) {
                    PMSDKVec3d onTable;
                    PMSDKTableFrame.TryPixelToTable(new PMSDKVec2d(x, y), rig.Camera, 0.0, out onTable, rig.CamTable);
                    PMSDKVec2d proj = rig.ProjectorPixel(onTable.X, onTable.Y, 0.0);
                    int i = y * w + x;
                    bool onPlay = Math.Abs(onTable.X) <= rig.PlayW * 0.5 && Math.Abs(onTable.Y) <= rig.PlayH * 0.5;
                    if (onPlay && rig.Projector.Contains(proj)) {
                        decoded[i] = new PMSDKGrayCodeDecode.Correspondence { Valid = true, ProjectorX = (int)Math.Floor(proj.X), ProjectorY = (int)Math.Floor(proj.Y) };
                        white[i] = 200;
                        black[i] = 20;
                    } else {
                        white[i] = 30;
                        black[i] = 25;
                    }
                }
            }
            List<PMSDKVec2d> cam, proj2;
            PMSDKTablePose.BuildCorrespondences(decoded, white, black, w, h, 40, 2, 8, out cam, out proj2);
            Assert.Greater(cam.Count, 2000);
            foreach (PMSDKVec2d p in proj2) {
                Assert.AreEqual(2.0, p.X % 4.0, 1e-9, "projector coordinates snap to the centre of a 4 px cell");
            }
            PMSDKTablePoseResult result;
            string error;
            Assert.IsTrue(PMSDKTablePose.TrySolve(cam, proj2, rig.TruthFrame(), rig.Camera, rig.Projector, null, out result, out error), error);
            double mm = PMSDKRigPose.TranslationDifferenceMm(result.ProjTable, rig.ProjTable);
            double deg = PMSDKRigPose.RotationDifferenceDeg(result.ProjTable, rig.ProjTable);
            Metric("C2 Gray-code 4 px cells (2 fine bits skipped): translation " + mm.ToString("0.000") + " mm, rotation " + deg.ToString("0.0000") + " deg, reprojection " + result.ReprojRmsPx.ToString("0.000") + " px");
            Assert.Less(mm, 2.0);
            Assert.Less(deg, 0.1);
        }

        // ------------------------------------------------------------------ C3

        private static PMSDKValidationReport Validate(PMSDKSyntheticRig rig, PMSDKTableFrame frame, PMSDKRigPose estimated, double crosshairNoisePx, int seed, bool withStep)
        {
            List<PMSDKValidationTarget> extra = null;
            if (withStep) {
                extra = new List<PMSDKValidationTarget> {
                    new PMSDKValidationTarget { Id = "S1", X = -300, Y = 0, Z = 120, OnStep = true },
                    new PMSDKValidationTarget { Id = "S2", X = 300, Y = 100, Z = 120, OnStep = true },
                };
            }
            List<PMSDKValidationTarget> targets = PMSDKTableValidation.GenerateTargets(rig.PlayW, rig.PlayH, 5, 3, 100.0, extra);
            Random r = new Random(seed);
            List<PMSDKVec2d> measured = new List<PMSDKVec2d>();
            foreach (PMSDKValidationTarget t in targets) {
                PMSDKVec2d drawn;
                Assert.IsTrue(PMSDKTableValidation.TryProjectorPixel(estimated, rig.Projector, t.X, t.Y, t.Z, out drawn), "crosshair " + t.Id + " is inside the raster");
                PMSDKVec3d lands = rig.LandingOfProjectorPixel(drawn, t.Z);
                PMSDKVec2d camPx = rig.CameraPixel(lands.X, lands.Y, lands.Z);
                camPx = new PMSDKVec2d(camPx.X + crosshairNoisePx * PMSDKSyntheticRig.Gauss(r), camPx.Y + crosshairNoisePx * PMSDKSyntheticRig.Gauss(r));
                double x, y;
                Assert.IsTrue(PMSDKTableValidation.TryLandingOnTable(frame, camPx, t.Z, out x, out y));
                measured.Add(new PMSDKVec2d(x, y));
            }
            return PMSDKTableValidation.Evaluate(targets, measured, estimated, rig.Projector, "P1", rig.PlayW, rig.PlayH);
        }

        [Test]
        public void C3_Targets_Are5x3InsideThePlayArea()
        {
            PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
            List<PMSDKValidationTarget> t = PMSDKTableValidation.GenerateDefaultTargets(rig.PlayW, rig.PlayH);
            Assert.AreEqual(15, t.Count);
            foreach (PMSDKValidationTarget p in t) {
                Assert.Less(Math.Abs(p.X), rig.PlayW * 0.5 - 99.0);
                Assert.Less(Math.Abs(p.Y), rig.PlayH * 0.5 - 99.0);
            }
            Assert.AreEqual(-1017.5, t[0].X, 1e-9);
            Assert.AreEqual(1017.5, t[4].X, 1e-9);
            Assert.AreEqual(0.0, t[7].Y, 1e-9);
        }

        [Test]
        public void C3_GroundTruthPose_ZeroResidual_AndStepTarget()
        {
            PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
            PMSDKValidationReport report = Validate(rig, rig.TruthFrame(), rig.ProjTable, 0.0, 1, true);
            Assert.AreEqual(17, report.Points.Count);
            Assert.Less(report.MaxMm, 1e-6);
            Assert.IsTrue(report.Pass, report.Describe());
            // measured on the cloth plane instead of the Z = 120 step plane, a step point is off by tens of mm
            PMSDKValidationTarget s = new PMSDKValidationTarget { X = 300, Y = 100, Z = 120 };
            PMSDKVec2d drawn;
            PMSDKTableValidation.TryProjectorPixel(rig.ProjTable, rig.Projector, s.X, s.Y, s.Z, out drawn);
            PMSDKVec3d lands = rig.LandingOfProjectorPixel(drawn, s.Z);
            double x, y;
            PMSDKTableValidation.TryLandingOnTable(rig.TruthFrame(), rig.CameraPixel(lands.X, lands.Y, lands.Z), 0.0, out x, out y);
            Assert.Greater(new PMSDKVec2d(x - s.X, y - s.Y).Length, 10.0);
        }

        [Test]
        public void C3_EndToEnd_Noiseless_SubMillimetre()
        {
            PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
            PMSDKTableFrame frame = rig.TruthFrame();
            PMSDKTablePoseResult pose = SolveC2(rig, frame, 0.0, 0.0, 1);
            PMSDKValidationReport report = Validate(rig, frame, pose.ProjTable, 0.0, 1, true);
            Metric("C3 noiseless chain: median " + report.MedianMm.ToString("0.0000") + " mm, max " + report.MaxMm.ToString("0.0000") + " mm -> " + report.Verdict);
            Assert.Less(report.MedianMm, 0.01);
            Assert.IsTrue(report.Pass);
        }

        [Test]
        public void C3_EndToEnd_Noisy_MedianBelow1mm()
        {
            double worstMedian = 0.0, worstMax = 0.0;
            for (int seed = 400; seed < 406; seed++) {
                PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
                PMSDKTableFrame frame = SolveC1(rig, 0.3, 1.03, 2.0, seed);
                PMSDKTablePoseResult pose = SolveC2(rig, frame, 0.3, 0.01, seed + 1);
                // The crosshair centre is a sub-pixel fit over a whole cross, ~0.1 px (a marker corner is not).
                PMSDKValidationReport report = Validate(rig, frame, pose.ProjTable, 0.1, seed + 2, false);
                worstMedian = Math.Max(worstMedian, report.MedianMm);
                worstMax = Math.Max(worstMax, report.MaxMm);
            }
            Metric("C3 noisy chain (C1+C2 noise, 0.1 px crosshair centres), worst of 6 seeds: median " + worstMedian.ToString("0.000") + " mm, max " + worstMax.ToString("0.000") + " mm");
            Assert.Less(worstMedian, 1.0);
            Assert.Less(worstMax, 3.0);
        }

        [Test]
        public void C3_WrongYUpConvention_FailsTheResidualCheck()
        {
            // The classic bug: the SDK raster is y UP (0..1), the pose math wants y-down pixels. Using the raster's y as a row
            // index flips the image vertically.
            PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
            PMSDKTableFrame frame = rig.TruthFrame();
            List<PMSDKVec2d> cam, proj;
            rig.Correspondences(10, 0.0, 0.0, 1, out cam, out proj);
            List<PMSDKVec2d> buggy = new List<PMSDKVec2d>();
            foreach (PMSDKVec2d p in proj) {
                double rx, ry;
                rig.Projector.PixelToRaster(p, out rx, out ry);
                buggy.Add(new PMSDKVec2d(rx * rig.Projector.Width, ry * rig.Projector.Height));
            }
            PMSDKTablePoseResult result;
            string error;
            bool solved = PMSDKTablePose.TrySolve(cam, buggy, frame, rig.Camera, rig.Projector, null, out result, out error);
            if (solved) {
                Metric("C3 wrong y-up convention solved with reprojection " + result.ReprojRmsPx.ToString("0.00") + " px, inliers " + result.InlierRatio.ToString("0.00"));
                PMSDKValidationReport report;
                try {
                    report = Validate(rig, frame, result.ProjTable, 0.0, 1, false);
                } catch (AssertionException) {
                    Metric("C3 wrong y-up convention: crosshairs fall outside the projector raster (caught)");
                    report = null;
                }
                if (report != null) {
                    Metric("C3 wrong y-up convention: median " + report.MedianMm.ToString("0.0") + " mm, max " + report.MaxMm.ToString("0.0") + " mm -> " + report.Verdict);
                    Assert.IsFalse(report.Pass, "validation must catch the y-up bug: " + report.Describe());
                }
            } else {
                Metric("C3 wrong y-up convention: solve refused (" + error + ")");
                Assert.IsNotEmpty(error);
            }
            // The right conversion through the helper passes.
            List<PMSDKVec2d> fixedUp = new List<PMSDKVec2d>();
            foreach (PMSDKVec2d p in proj) {
                double rx, ry;
                rig.Projector.PixelToRaster(p, out rx, out ry);
                fixedUp.Add(rig.Projector.RasterToPixel(rx, ry));
            }
            Assert.IsTrue(PMSDKTablePose.TrySolve(cam, fixedUp, frame, rig.Camera, rig.Projector, null, out result, out error), error);
            Assert.IsTrue(Validate(rig, frame, result.ProjTable, 0.0, 1, false).Pass);
        }

        [Test]
        public void C3_MissingCrosshairOrLimits_Fail()
        {
            PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
            List<PMSDKValidationTarget> targets = PMSDKTableValidation.GenerateDefaultTargets(rig.PlayW, rig.PlayH);
            List<PMSDKVec2d> measured = new List<PMSDKVec2d>();
            foreach (PMSDKValidationTarget t in targets) {
                measured.Add(new PMSDKVec2d(t.X, t.Y));
            }
            measured[3] = new PMSDKVec2d(double.NaN, double.NaN);
            PMSDKValidationReport report = PMSDKTableValidation.Evaluate(targets, measured, rig.ProjTable, rig.Projector, "P1", rig.PlayW, rig.PlayH);
            Assert.AreEqual(1, report.Missing);
            Assert.IsFalse(report.Pass);
            measured[3] = new PMSDKVec2d(targets[3].X, targets[3].Y);
            measured[0] = new PMSDKVec2d(targets[0].X + 3.5, targets[0].Y);
            Assert.IsFalse(PMSDKTableValidation.Evaluate(targets, measured, rig.ProjTable, rig.Projector, "P1", rig.PlayW, rig.PlayH).Pass, "max 3.5 mm > 3 mm");
            measured[0] = new PMSDKVec2d(targets[0].X + 2.9, targets[0].Y);
            Assert.IsTrue(PMSDKTableValidation.Evaluate(targets, measured, rig.ProjTable, rig.Projector, "P1", rig.PlayW, rig.PlayH).Pass);
            for (int i = 0; i < 9; i++) {
                measured[i] = new PMSDKVec2d(targets[i].X + 2.5, targets[i].Y);
            }
            Assert.IsFalse(PMSDKTableValidation.Evaluate(targets, measured, rig.ProjTable, rig.Projector, "P1", rig.PlayW, rig.PlayH).Pass, "median 2.5 mm > 2 mm");
        }

        [Test]
        public void C3_ReportFiles_JsonAndPng()
        {
            PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
            PMSDKValidationReport report = Validate(rig, rig.TruthFrame(), rig.ProjTable, 0.1, 9, false);
            string folder = Path.Combine(Path.GetTempPath(), "pmartgen_c3_" + Guid.NewGuid().ToString("N"));
            try {
                PMSDKTableValidation.WriteReport(folder, report);
                Assert.Greater(new FileInfo(Path.Combine(folder, "validation_report.png")).Length, 500);
                PMSDKValidationReport back = JsonUtility.FromJson<PMSDKValidationReport>(File.ReadAllText(Path.Combine(folder, "validation_report.json")));
                Assert.AreEqual(15, back.Points.Count);
                Assert.AreEqual(report.MedianMm, back.MedianMm, 1e-9);
                Assert.AreEqual("PASS", back.Verdict);
                string keep = Environment.GetEnvironmentVariable("PMSDK_CALIB_REPORT_DIR");
                if (!string.IsNullOrEmpty(keep)) {
                    PMSDKTableValidation.WriteReport(keep, report);
                }
            } finally {
                if (Directory.Exists(folder)) {
                    Directory.Delete(folder, true);
                }
            }
        }

        // ------------------------------------------------------------------ C4

        private static PMSDKRigProfile BuildProfile(out PMSDKSyntheticRig rig, out PMSDKTablePoseResult pose)
        {
            rig = new PMSDKSyntheticRig();
            PMSDKTableFrame frame = SolveC1(rig, 0.3, 1.03, 2.0, 500);
            List<PMSDKVec2d> cam, proj;
            rig.Correspondences(10, 0.3, 0.01, 501, out cam, out proj);
            string error;
            Assert.IsTrue(PMSDKTablePose.TrySolve(cam, proj, frame, rig.Camera, rig.Projector, null, out pose, out error), error);
            PMSDKValidationReport report = Validate(rig, frame, pose.ProjTable, 0.1, 502, false);
            PMSDKRigProfile profile = new PMSDKRigProfile {
                RigId = "sim-pooltable-8ft", CreatedUtc = "2026-12-18T10:00:00Z", Synthetic = true, Notes = "unit test", SdkVersion = "0.1.0",
                PlayWidthMm = rig.PlayW, PlayHeightMm = rig.PlayH, PlaneInCam = new[] { frame.PlaneNormalCam.X, frame.PlaneNormalCam.Y, frame.PlaneNormalCam.Z, frame.PlaneDistanceCamMm },
                ReadabilityCellMm = 10.0, ReadabilityPxNeeded = 24.0,
            };
            foreach (PMSDKTableMarker m in rig.MarkerTruth) {
                profile.CornerMarkersMm.Add(new[] { m.TableMm.X, m.TableMm.Y });
            }
            profile.SetDefaultPlayArea();
            profile.AddCamera("CAM_A", "OV9782", rig.Camera, "opencv-rational-14", new[] { 2.9864, 0.81534, -2.1576e-05, 0.00016559, 0.010826, 3.342, 1.6942, 0.10427, 0, 0, 0, 0, 0, 0 }, frame);
            profile.AddProjector("P1", "SMX MX-LK4800ST", rig.Projector, pose, report);
            return profile;
        }

        [Test]
        public void C4_RoundTrip_ReproducesPosesExactly()
        {
            PMSDKSyntheticRig rig;
            PMSDKTablePoseResult pose;
            PMSDKRigProfile profile = BuildProfile(out rig, out pose);
            string root = Path.Combine(Path.GetTempPath(), "pmartgen_rig_" + Guid.NewGuid().ToString("N"));
            string path = PMSDKRigProfileExport.DefaultPath(root, "sim-pooltable-8ft");
            try {
                PMSDKRigProfileExport.Write(path, profile);
                PMSDKRigProfile back = PMSDKRigProfileExport.Load(path);
                Assert.AreEqual(profile.RigId, back.RigId);
                Assert.AreEqual(PMSDKRigProfile.SchemaId, back.Schema);
                CollectionAssert.AreEqual(profile.Projectors[0].TProjTable, back.Projectors[0].TProjTable);
                CollectionAssert.AreEqual(profile.Projectors[0].K, back.Projectors[0].K);
                CollectionAssert.AreEqual(profile.Cameras[0].TCamTable, back.Cameras[0].TCamTable);
                CollectionAssert.AreEqual(profile.Cameras[0].K, back.Cameras[0].K);
                CollectionAssert.AreEqual(profile.Cameras[0].Dist, back.Cameras[0].Dist);
                Assert.AreEqual(profile.Projectors[0].ReprojRmsPx.Value, back.Projectors[0].ReprojRmsPx.Value);
                Assert.AreEqual(profile.Projectors[0].Validation.MedianMm, back.Projectors[0].Validation.MedianMm);
                Assert.AreEqual(profile.Projectors[0].Validation.Pass, back.Projectors[0].Validation.Pass);
                PMSDKRigPose reloaded = PMSDKRigProfile.Pose(back.Projectors[0].TProjTable);
                Assert.AreEqual(0.0, PMSDKRigPose.TranslationDifferenceMm(reloaded, pose.ProjTable), 0.0);
                Assert.AreEqual(0.0, PMSDKRigPose.RotationDifferenceDeg(reloaded, pose.ProjTable), 1e-6);
                Assert.AreEqual(PMSDKRigProfileExport.ToJson(profile), PMSDKRigProfileExport.ToJson(back), "re-export of the reloaded profile is identical text");
                Metric("C4 round trip: identical JSON text and bit-identical matrices (" + new FileInfo(path).Length + " bytes)");
            } finally {
                if (Directory.Exists(root)) {
                    Directory.Delete(root, true);
                }
            }
        }

        private static PMSDKJsonObject LoadSchema()
        {
            string package = UnityEditor.PackageManager.PackageInfo.FindForAssembly(typeof(PMSDKRigProfile).Assembly).resolvedPath;
            string path = Path.Combine(package, "Tests/Editor/TestData/rig.schema.json");
            return (PMSDKJsonObject)PMSDKJson.Parse(File.ReadAllText(path));
        }

        [Test]
        public void C4_Output_ValidatesAgainstRigSchema()
        {
            PMSDKSyntheticRig rig;
            PMSDKTablePoseResult pose;
            PMSDKRigProfile profile = BuildProfile(out rig, out pose);
            PMSDKJsonObject schema = LoadSchema();
            List<string> errors = PMSDKJsonSchemaCheck.Validate(schema, PMSDKJson.Parse(PMSDKRigProfileExport.ToJson(profile)));
            Assert.IsEmpty(errors, string.Join("\n", errors.ToArray()));
            profile.Projectors[0].Validation = null;
            profile.Projectors[0].ReprojRmsPx = null;
            errors = PMSDKJsonSchemaCheck.Validate(schema, PMSDKJson.Parse(PMSDKRigProfileExport.ToJson(profile)));
            Assert.IsEmpty(errors, string.Join("\n", errors.ToArray()));
        }

        [Test]
        public void C4_SchemaCheck_CatchesBrokenProfiles()
        {
            PMSDKSyntheticRig rig;
            PMSDKTablePoseResult pose;
            PMSDKRigProfile profile = BuildProfile(out rig, out pose);
            PMSDKJsonObject schema = LoadSchema();
            string json = PMSDKRigProfileExport.ToJson(profile);
            Assert.IsEmpty(PMSDKJsonSchemaCheck.Validate(schema, PMSDKJson.Parse(json)));

            PMSDKJsonObject noPlay = (PMSDKJsonObject)PMSDKJson.Parse(json);
            noPlay["playArea"] = null;
            Assert.IsNotEmpty(PMSDKJsonSchemaCheck.Validate(schema, noPlay));

            PMSDKJsonObject extra = (PMSDKJsonObject)PMSDKJson.Parse(json);
            extra["surprise"] = 1.0;
            Assert.IsNotEmpty(PMSDKJsonSchemaCheck.Validate(schema, extra));

            PMSDKJsonObject badMatrix = (PMSDKJsonObject)PMSDKJson.Parse(json);
            PMSDKJsonObject proj = (PMSDKJsonObject)((List<object>)badMatrix["projectors"])[0];
            ((List<object>)proj["T_proj_table"]).RemoveAt(3);
            Assert.IsNotEmpty(PMSDKJsonSchemaCheck.Validate(schema, badMatrix));

            PMSDKJsonObject wrongSchema = (PMSDKJsonObject)PMSDKJson.Parse(json);
            wrongSchema["schema"] = "pmartgen.rig/2";
            Assert.IsNotEmpty(PMSDKJsonSchemaCheck.Validate(schema, wrongSchema));
        }

        [Test]
        public void C4_Export_RefusesInvalidProfiles()
        {
            PMSDKSyntheticRig rig;
            PMSDKTablePoseResult pose;
            PMSDKRigProfile profile = BuildProfile(out rig, out pose);
            profile.RigId = "Bad Id";
            Assert.Throws<InvalidOperationException>(delegate { PMSDKRigProfileExport.ToJson(profile); });
            profile.RigId = "ok-id";
            profile.Cameras[0].Model = "fisheye";
            Assert.Throws<InvalidOperationException>(delegate { PMSDKRigProfileExport.ToJson(profile); });
        }

        [Test]
        public void C4_Loader_ReadsThePMArtGenSimProfile()
        {
            string path = @"C:\UnrealProject\PMArtGen\config\rigs\sim-pooltable-8ft\rig_calibration.json";
            if (!File.Exists(path)) {
                Assert.Ignore("PMArtGen sim profile not on this machine.");
            }
            PMSDKRigProfile profile = PMSDKRigProfileExport.Load(path);
            PMSDKSyntheticRig rig = new PMSDKSyntheticRig();
            Assert.AreEqual("sim-pooltable-8ft", profile.RigId);
            Assert.AreEqual(2235.0, profile.PlayWidthMm);
            Assert.AreEqual(2, profile.Cameras.Count);
            CollectionAssert.AreEqual(rig.ProjTable.ToMatrix(), profile.Projectors[0].TProjTable);
            CollectionAssert.AreEqual(rig.CamTable.ToMatrix(), profile.Cameras[0].TCamTable);
            Assert.AreEqual(rig.Projector.Cy, profile.Projectors[0].K[5]);
            Assert.IsFalse(profile.Projectors[0].ReprojRmsPx.HasValue);
            Assert.IsEmpty(PMSDKJsonSchemaCheck.Validate(LoadSchema(), PMSDKJson.Parse(File.ReadAllText(path))));
            Assert.IsEmpty(PMSDKJsonSchemaCheck.Validate(LoadSchema(), PMSDKJson.Parse(PMSDKRigProfileExport.ToJson(profile))));
        }

        [Test]
        public void Json_RoundTripsDoublesBitExactly()
        {
            double[] values = { 0.1, 1.0 / 3.0, -2.1576e-05, 1e300, 5e-324, 123456789.123456789, Math.PI };
            List<object> list = new List<object>();
            foreach (double v in values) {
                list.Add(v);
            }
            List<object> back = (List<object>)PMSDKJson.Parse(PMSDKJson.Serialize(list, true));
            for (int i = 0; i < values.Length; i++) {
                Assert.AreEqual(values[i], (double)back[i], 0.0);
            }
            Assert.IsNull(PMSDKJson.Parse("null"));
            Assert.Throws<FormatException>(delegate { PMSDKJson.Parse("{\"a\": [1, 2"); });
        }
    }
}
