using System;
using System.Collections.Generic;

namespace vxpmsdk.Components
{
    /// <summary>Result of C2: T_proj_table (table -> projector) with its quality figures.</summary>
    public sealed class PMSDKTablePoseResult
    {
        /// <summary>T_proj_table: p_proj = T_proj_table * p_table (OpenCV projector frame, mm).</summary>
        public PMSDKRigPose ProjTable;
        /// <summary>Reprojection error in projector pixels over the inliers, standard 2D RMS sqrt(mean(du^2+dv^2)).</summary>
        public double ReprojRmsPx;
        /// <summary>Same, per axis (RMS / sqrt 2): comparable with a per-axis pixel noise figure.</summary>
        public double ReprojRmsPerAxisPx;
        public double InlierRatio;
        public int Inliers;
        public int Used;
        /// <summary>Correspondences dropped before the solve (invalid, off the table, behind the camera, outside the projector raster).</summary>
        public int Skipped;
        public PMSDKPinhole Projector;
        /// <summary>Lens that was held fixed.</summary>
        public double FocalPx;
        public double PrincipalY;
    }

    /// <summary>
    /// C2: pose of a projector on the flat table with a FIXED lens. Each Gray-code correspondence (camera pixel ->
    /// projector pixel) is undistorted, turned into a camera ray and intersected with the table plane (from C1) to a
    /// 3D table point; the planar points and their projector pixels then give T_proj_table by RANSAC homography PnP and
    /// Levenberg-Marquardt refinement (lens fixed: f and cy from lens.json / the fixed lens, cx = W/2, square pixels).
    /// Valid on a single flat plane because K is known.
    /// </summary>
    public static class PMSDKTablePose
    {
        public sealed class Options
        {
            public double InlierThresholdPx = 2.0;
            /// <summary>Use at most this many correspondences (random subset) to bound the RANSAC / LM time.</summary>
            public int MaxPoints = 8000;
            public int Seed = 11;
            public int MinPoints = 50;
            /// <summary>Only the points inside this table rectangle (mm, centred) are used; 0 = no limit.</summary>
            public double LimitHalfWidthMm = 0.0;
            public double LimitHalfHeightMm = 0.0;
        }

        /// <summary>
        /// Solve from correspondences. <paramref name="cameraPx"/> are UNDISTORTED camera pixels (use
        /// <see cref="PMSDKTableCalibration.Undistort"/>), <paramref name="projectorPx"/> are projector pixels with a
        /// TOP-LEFT origin and y DOWN (not the SDK raster, which is y up: convert with PMSDKPinhole.RasterToPixel).
        /// </summary>
        public static bool TrySolve(IList<PMSDKVec2d> cameraPx, IList<PMSDKVec2d> projectorPx, PMSDKTableFrame frame, PMSDKPinhole camera,
            PMSDKPinhole projector, Options options, out PMSDKTablePoseResult result, out string error)
        {
            result = null;
            error = "";
            if (cameraPx == null || projectorPx == null || cameraPx.Count != projectorPx.Count) {
                error = "C2: camera and projector pixel lists differ in length.";
                return false;
            }
            if (frame == null || frame.CamTable == null) {
                error = "C2 needs the table frame (C1).";
                return false;
            }
            if (projector.Fx <= 0.0 || projector.Fy <= 0.0) {
                error = "C2 needs the fixed projector lens (focal, lens centre y).";
                return false;
            }
            options = options ?? new Options();
            int total = cameraPx.Count;
            List<int> order = new List<int>(total);
            for (int i = 0; i < total; i++) {
                order.Add(i);
            }
            Random random = new Random(options.Seed);
            if (total > options.MaxPoints) {
                for (int i = total - 1; i > 0; i--) {
                    int j = random.Next(i + 1);
                    int t = order[i];
                    order[i] = order[j];
                    order[j] = t;
                }
            }
            List<PMSDKVec2d> plane = new List<PMSDKVec2d>();
            List<PMSDKVec2d> pix = new List<PMSDKVec2d>();
            int skipped = 0;
            foreach (int i in order) {
                if (plane.Count >= options.MaxPoints) {
                    break;
                }
                PMSDKVec2d p = projectorPx[i];
                PMSDKVec3d onTable;
                if (double.IsNaN(p.X + p.Y) || !projector.Contains(p) ||
                    !PMSDKTableFrame.TryPixelToTable(cameraPx[i], camera, 0.0, out onTable, frame.CamTable)) {
                    skipped++;
                    continue;
                }
                if (options.LimitHalfWidthMm > 0.0 && Math.Abs(onTable.X) > options.LimitHalfWidthMm ||
                    options.LimitHalfHeightMm > 0.0 && Math.Abs(onTable.Y) > options.LimitHalfHeightMm) {
                    skipped++;
                    continue;
                }
                plane.Add(new PMSDKVec2d(onTable.X, onTable.Y));
                pix.Add(p);
            }
            if (plane.Count < options.MinPoints) {
                error = "C2: only " + plane.Count + " usable correspondences on the table (need " + options.MinPoints + ").";
                return false;
            }
            PMSDKPlanarPose.Options planar = new PMSDKPlanarPose.Options { InlierThresholdPx = options.InlierThresholdPx, Seed = options.Seed };
            PMSDKPlanarPoseResult solved;
            if (!PMSDKPlanarPose.TrySolve(plane, pix, projector, planar, out solved, out error)) {
                error = "C2: " + error;
                return false;
            }
            result = new PMSDKTablePoseResult {
                ProjTable = solved.Pose,
                ReprojRmsPx = solved.RmsPx,
                ReprojRmsPerAxisPx = solved.RmsPerAxisPx,
                InlierRatio = solved.InlierRatio,
                Inliers = solved.Inliers,
                Used = solved.Total,
                Skipped = skipped,
                Projector = projector,
                FocalPx = projector.Fx,
                PrincipalY = projector.Cy,
            };
            return true;
        }

        /// <summary>
        /// Builds C2 input from a Gray-code decode: skips camera pixels that were not lit (white - black contrast too
        /// low), and optionally the undecodable fine bits. The camera is coarser than the projector, so the finest
        /// <paramref name="skipFineBits"/> bits of a decoded projector coordinate are noise: the coordinate is replaced by
        /// the centre of its 2^skipFineBits-pixel cell (0 keeps full resolution; the planar fit averages the rest).
        /// Outputs RAW camera pixels (OpenCV convention, the pixel index is its centre, like the existing SDK calibration) and projector pixels (continuous coordinates as in (p + 0.5) / size: top-left origin, y down, cell centres).
        /// </summary>
        public static void BuildCorrespondences(PMSDKGrayCodeDecode.Correspondence[] decoded, byte[] white, byte[] black, int camWidth, int camHeight,
            int minContrast, int skipFineBits, int stride, out List<PMSDKVec2d> cameraPx, out List<PMSDKVec2d> projectorPx)
        {
            cameraPx = new List<PMSDKVec2d>();
            projectorPx = new List<PMSDKVec2d>();
            int cell = 1 << Math.Max(0, skipFineBits);
            stride = Math.Max(1, stride);
            for (int y = 0; y < camHeight; y += stride) {
                for (int x = 0; x < camWidth; x += stride) {
                    int i = y * camWidth + x;
                    if (!decoded[i].Valid) {
                        continue;
                    }
                    if (white != null && black != null && white[i] - black[i] < minContrast) {
                        continue;
                    }
                    double px = (decoded[i].ProjectorX / cell) * (double)cell + cell * 0.5;
                    double py = (decoded[i].ProjectorY / cell) * (double)cell + cell * 0.5;
                    cameraPx.Add(new PMSDKVec2d(x, y));
                    projectorPx.Add(new PMSDKVec2d(px, py));
                }
            }
        }
    }
}
