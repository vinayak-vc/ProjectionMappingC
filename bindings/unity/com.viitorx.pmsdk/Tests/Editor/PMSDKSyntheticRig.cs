using NUnit.Framework;
using System;
using System.Collections.Generic;
using vxpmsdk.Components;

namespace vxpmsdk.Tests
{
    /// <summary>
    /// Synthetic pool-table rig for the table calibration (C1-C4), mirroring PMArtGen config/rigs/sim-pooltable-8ft:
    /// camera 1200 mm above the table centre looking down (T_cam_table = diag(1,-1,-1) + (0,0,1200)), projector lens 1350 mm
    /// above the table at (0, -680) looking down, K = [[901,0,960],[0,901,1123.2],[0,0,1]], 1920 x 1080.
    /// All numbers are exact ground truth; noise is added explicitly.
    /// </summary>
    internal sealed class PMSDKSyntheticRig
    {
        public PMSDKPinhole Camera = new PMSDKPinhole(569.254, 568.908, 638.422, 403.061, 1280, 800);
        public PMSDKPinhole Projector = new PMSDKPinhole(901, 901, 960, 1123.2, 1920, 1080);
        public PMSDKRigPose CamTable = PMSDKRigPose.FromMatrix(new double[] { 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, -1, 1200, 0, 0, 0, 1 });
        public PMSDKRigPose ProjTable = PMSDKRigPose.FromMatrix(new double[] { 1, 0, 0, 0, 0, -1, 0, -680, 0, 0, -1, 1350, 0, 0, 0, 1 });
        public double PlayW = 2235.0;
        public double PlayH = 1118.0;

        /// <summary>Measured marker centres (mm) in the table frame, ids 46..49 at the four play-surface corners (inset 60 mm).</summary>
        public readonly PMSDKTableMarker[] MarkerTruth;

        public PMSDKSyntheticRig()
        {
            double mx = PlayW * 0.5 - 60.0, my = PlayH * 0.5 - 60.0;
            MarkerTruth = new[] {
                new PMSDKTableMarker(46, new PMSDKVec2d(), new PMSDKVec2d(+mx, +my)),
                new PMSDKTableMarker(47, new PMSDKVec2d(), new PMSDKVec2d(+mx, -my)),
                new PMSDKTableMarker(48, new PMSDKVec2d(), new PMSDKVec2d(-mx, -my)),
                new PMSDKTableMarker(49, new PMSDKVec2d(), new PMSDKVec2d(-mx, +my)),
            };
        }

        public static double Gauss(Random r)
        {
            double u1 = 1.0 - r.NextDouble();
            double u2 = r.NextDouble();
            return Math.Sqrt(-2.0 * Math.Log(u1)) * Math.Cos(2.0 * Math.PI * u2);
        }

        /// <summary>Camera pixel (undistorted) of a table point.</summary>
        public PMSDKVec2d CameraPixel(double x, double y, double z)
        {
            PMSDKVec2d px;
            Camera.Project(CamTable.Apply(new PMSDKVec3d(x, y, z)), out px);
            return px;
        }

        public PMSDKVec2d ProjectorPixel(double x, double y, double z)
        {
            PMSDKVec2d px;
            Projector.Project(ProjTable.Apply(new PMSDKVec3d(x, y, z)), out px);
            return px;
        }

        /// <summary>Where a projector pixel really lands on the plane Z = z of the table, mm.</summary>
        public PMSDKVec3d LandingOfProjectorPixel(PMSDKVec2d projectorPixel, double z)
        {
            PMSDKVec3d point;
            PMSDKTableFrame.TryPixelToTable(projectorPixel, Projector, z, out point, ProjTable);
            return point;
        }

        public List<PMSDKTableMarker> Markers(double pixelNoise, int seed)
        {
            Random r = new Random(seed);
            List<PMSDKTableMarker> list = new List<PMSDKTableMarker>();
            foreach (PMSDKTableMarker m in MarkerTruth) {
                PMSDKVec2d px = CameraPixel(m.TableMm.X, m.TableMm.Y, 0.0);
                px = new PMSDKVec2d(px.X + pixelNoise * Gauss(r), px.Y + pixelNoise * Gauss(r));
                list.Add(new PMSDKTableMarker(m.Id, px, m.TableMm));
            }
            return list;
        }

        /// <summary>Empty-table depth image: z along the optical axis, mm, scaled (the OAK was ~3 % off) plus Gaussian noise.</summary>
        public ushort[] Depth(double scale, double noiseMm, int seed)
        {
            Random r = new Random(seed);
            ushort[] depth = new ushort[Camera.Width * Camera.Height];
            for (int y = 0; y < Camera.Height; y++) {
                for (int x = 0; x < Camera.Width; x++) {
                    PMSDKVec3d onTable;
                    if (!PMSDKTableFrame.TryPixelToTable(new PMSDKVec2d(x, y), Camera, 0.0, out onTable, CamTable)) {
                        continue;
                    }
                    double z = CamTable.Apply(onTable).Z * scale + noiseMm * Gauss(r);
                    depth[y * Camera.Width + x] = (ushort)Math.Max(0, Math.Round(z));
                }
            }
            return depth;
        }

        /// <summary>
        /// Gray-code-like correspondences over the play surface: a regular camera pixel grid, the projector pixel that lights
        /// each table point, camera noise (px, per axis) on the camera side and a fraction of random-projector-pixel outliers.
        /// Camera pixels are undistorted (ideal pinhole); projector pixels are top-left / y-down.
        /// </summary>
        public void Correspondences(int stride, double cameraNoisePx, double outlierFraction, int seed, out List<PMSDKVec2d> cameraPx, out List<PMSDKVec2d> projectorPx)
        {
            Random r = new Random(seed);
            cameraPx = new List<PMSDKVec2d>();
            projectorPx = new List<PMSDKVec2d>();
            for (int y = 0; y < Camera.Height; y += stride) {
                for (int x = 0; x < Camera.Width; x += stride) {
                    PMSDKVec3d onTable;
                    if (!PMSDKTableFrame.TryPixelToTable(new PMSDKVec2d(x, y), Camera, 0.0, out onTable, CamTable)) {
                        continue;
                    }
                    if (Math.Abs(onTable.X) > PlayW * 0.5 || Math.Abs(onTable.Y) > PlayH * 0.5) {
                        continue;
                    }
                    PMSDKVec2d proj = ProjectorPixel(onTable.X, onTable.Y, 0.0);
                    if (!Projector.Contains(proj)) {
                        continue;
                    }
                    PMSDKVec2d cam = new PMSDKVec2d(x + cameraNoisePx * Gauss(r), y + cameraNoisePx * Gauss(r));
                    if (r.NextDouble() < outlierFraction) {
                        proj = new PMSDKVec2d(r.NextDouble() * Projector.Width, r.NextDouble() * Projector.Height);
                    }
                    cameraPx.Add(cam);
                    projectorPx.Add(proj);
                }
            }
        }

        public PMSDKTableFrame TruthFrame()
        {
            PMSDKTableFrame frame;
            string error;
            Assert.IsTrue(PMSDKTableFrame.TrySolveFromMarkers(Markers(0.0, 1), Camera, out frame, out error), error);
            return frame;
        }
    }
}
