using System;
using System.Collections.Generic;

namespace vxpmsdk.Components
{
    /// <summary>One corner marker: where the camera sees its centre and where the operator measured it on the table.</summary>
    public struct PMSDKTableMarker
    {
        public int Id;
        /// <summary>Marker centre in the UNDISTORTED camera image, pixels (top-left origin).</summary>
        public PMSDKVec2d Pixel;
        /// <summary>Measured marker centre in the table frame T, mm (+X to the A end, +Y across, Z = 0 on the play surface).</summary>
        public PMSDKVec2d TableMm;

        public PMSDKTableMarker(int id, PMSDKVec2d pixel, PMSDKVec2d tableMm)
        {
            Id = id;
            Pixel = pixel;
            TableMm = tableMm;
        }
    }

    /// <summary>
    /// Marker detection hook. The SDK has no ArUco detector in its native core, and the OAK wrapper delivers grey
    /// frames only, so the detector is supplied by the host (PMTrack's OpenCV ArUco, DICT_4X4_50, ids 46..49,
    /// 100 mm). Contract: return the marker CENTRES in raw camera pixels; the caller undistorts them
    /// (PMSDKTableCalibration.Undistort) and pairs them with the operator's measured table positions.
    /// </summary>
    public interface IPMSDKMarkerDetector
    {
        bool TryDetect(byte[] gray, int width, int height, out int[] ids, out PMSDKVec2d[] centresPx, out string error);
    }

    /// <summary>
    /// C1: the table frame in the camera frame. The camera sees the empty table; a robust (RANSAC) plane fit of the
    /// depth gives the table normal; the four corner markers at operator-measured positions give origin, axes and the
    /// METRIC SCALE. The scale is the ratio of measured to camera-derived marker distances, never the depth median
    /// (the OAK depth was ~3 % off on hardware, D-053).
    ///
    /// Frames: table T (mm, origin play-surface centre, +X to the A end, +Y across, +Z up); camera OpenCV.
    /// <see cref="CamTable"/> is T_cam_table: p_cam = T_cam_table * p_table.
    /// </summary>
    public sealed class PMSDKTableFrame
    {
        public sealed class Options
        {
            /// <summary>RANSAC inlier distance of the depth points to the plane, in the depth's own (unscaled) mm.</summary>
            public double PlaneThresholdMm = 8.0;
            public int PlaneIterations = 400;
            public int Seed = 7;
            public int DepthStride = 6;
            public double MaxDepthMm = 10000.0;
            public int MinPlanePoints = 200;
        }

        /// <summary>T_cam_table (table -> camera).</summary>
        public PMSDKRigPose CamTable;
        /// <summary>T_table_cam (camera -> table).</summary>
        public PMSDKRigPose TableCam;
        /// <summary>RMS distance of the plane inliers to the fitted plane, mm after the metric scale correction.</summary>
        public double PlaneRmsMm;
        public int PlanePoints;
        public int PlaneInliers;
        /// <summary>Plane in the camera frame after scaling: n . p + d = 0, |n| = 1, normal facing the camera. d is in true mm.</summary>
        public PMSDKVec3d PlaneNormalCam;
        public double PlaneDistanceCamMm;
        /// <summary>true-mm / depth-mm: how wrong the depth scale was (1.00 = depth correct; 0.97 = depth 3 % too long).</summary>
        public double DepthScaleCorrection = 1.0;
        public int[] MarkerIds;
        /// <summary>Distance between each marker's table position computed from the camera and the operator's measurement, mm.</summary>
        public double[] MarkerResidualMm;
        public double MaxMarkerResidualMm;
        /// <summary>Worst |camera-derived - measured| over all marker pairs, mm (plan: within 2 mm).</summary>
        public double MaxPairDistanceErrorMm;
        /// <summary>The intrinsics of the camera this frame was solved for.</summary>
        public PMSDKPinhole Camera;

        // ------------------------------------------------------------------ depth -> points

        /// <summary>
        /// Back-projects an empty-table depth image (mm along the optical axis, 0 = invalid, camera-aligned and
        /// undistorted like <paramref name="camera"/>) to camera-frame points.
        /// </summary>
        public static List<PMSDKVec3d> PointsFromDepth(ushort[] depthMm, PMSDKPinhole camera, Options options)
        {
            options = options ?? new Options();
            List<PMSDKVec3d> points = new List<PMSDKVec3d>();
            int stride = Math.Max(1, options.DepthStride);
            for (int y = 0; y < camera.Height; y += stride) {
                for (int x = 0; x < camera.Width; x += stride) {
                    ushort d = depthMm[y * camera.Width + x];
                    if (d == 0 || d > options.MaxDepthMm) {
                        continue;
                    }
                    points.Add(new PMSDKVec3d((x - camera.Cx) / camera.Fx * d, (y - camera.Cy) / camera.Fy * d, d));
                }
            }
            return points;
        }

        // ------------------------------------------------------------------ plane

        /// <summary>RANSAC plane n.p + d = 0 (|n| = 1, d >= 0 so the normal faces the camera at the origin), then a least-squares refit of the inliers.</summary>
        public static bool TryFitPlane(IList<PMSDKVec3d> points, Options options, out PMSDKVec3d normal, out double d, out double rms, out int inliers, out string error)
        {
            options = options ?? new Options();
            normal = new PMSDKVec3d(0, 0, 1);
            d = 0.0;
            rms = 0.0;
            inliers = 0;
            error = "";
            int n = points != null ? points.Count : 0;
            if (n < Math.Max(3, options.MinPlanePoints)) {
                error = "Table plane fit needs more depth points (" + n + ").";
                return false;
            }
            Random random = new Random(options.Seed);
            PMSDKVec3d bestN = new PMSDKVec3d();
            double bestD = 0.0;
            double bestCost = double.MaxValue;
            double thr = options.PlaneThresholdMm;
            for (int iter = 0; iter < options.PlaneIterations; iter++) {
                int a = random.Next(n), b = random.Next(n), c = random.Next(n);
                if (a == b || b == c || a == c) {
                    continue;
                }
                PMSDKVec3d nn = PMSDKVec3d.Cross(points[b] - points[a], points[c] - points[a]);
                double len = nn.Length;
                if (len < 1e-6) {
                    continue;
                }
                nn = nn * (1.0 / len);
                double dd = -PMSDKVec3d.Dot(nn, points[a]);
                double cost = 0.0;
                for (int i = 0; i < n; i++) {
                    double dist = Math.Abs(PMSDKVec3d.Dot(nn, points[i]) + dd);
                    cost += dist < thr ? dist * dist : thr * thr;
                }
                if (cost < bestCost) {
                    bestCost = cost;
                    bestN = nn;
                    bestD = dd;
                }
            }
            if (bestCost == double.MaxValue) {
                error = "Table plane fit failed (degenerate points).";
                return false;
            }
            // Least-squares refit of the inliers (twice).
            for (int round = 0; round < 2; round++) {
                PMSDKVec3d centroid = new PMSDKVec3d();
                int count = 0;
                for (int i = 0; i < n; i++) {
                    if (Math.Abs(PMSDKVec3d.Dot(bestN, points[i]) + bestD) < thr) {
                        centroid = centroid + points[i];
                        count++;
                    }
                }
                if (count < 3) {
                    error = "Too few depth points lie on the table plane.";
                    return false;
                }
                centroid = centroid * (1.0 / count);
                double[,] cov = new double[3, 3];
                for (int i = 0; i < n; i++) {
                    if (Math.Abs(PMSDKVec3d.Dot(bestN, points[i]) + bestD) >= thr) {
                        continue;
                    }
                    PMSDKVec3d q = points[i] - centroid;
                    double[] qa = { q.X, q.Y, q.Z };
                    for (int r = 0; r < 3; r++) {
                        for (int s = 0; s < 3; s++) {
                            cov[r, s] += qa[r] * qa[s];
                        }
                    }
                }
                double[] values;
                double[,] vectors;
                PMSDKLinAlg.SymmetricEigen(cov, out values, out vectors);
                int smallest = 0;
                for (int i = 1; i < 3; i++) {
                    if (values[i] < values[smallest]) {
                        smallest = i;
                    }
                }
                bestN = new PMSDKVec3d(vectors[0, smallest], vectors[1, smallest], vectors[2, smallest]).Normalized;
                bestD = -PMSDKVec3d.Dot(bestN, centroid);
            }
            if (bestD < 0.0) {
                bestN = bestN * -1.0;
                bestD = -bestD;
            }
            double sum = 0.0;
            inliers = 0;
            for (int i = 0; i < n; i++) {
                double dist = PMSDKVec3d.Dot(bestN, points[i]) + bestD;
                if (Math.Abs(dist) < thr) {
                    sum += dist * dist;
                    inliers++;
                }
            }
            normal = bestN;
            d = bestD;
            rms = inliers > 0 ? Math.Sqrt(sum / inliers) : 0.0;
            return true;
        }

        // ------------------------------------------------------------------ solve

        /// <summary>
        /// C1 from camera-frame plane points (empty table depth or triangulated depth) and the corner markers.
        /// Marker pixels must be undistorted; plane points are in the depth's own (possibly mis-scaled) mm.
        /// </summary>
        public static bool TrySolve(IList<PMSDKTableMarker> markers, IList<PMSDKVec3d> planePointsCam, PMSDKPinhole camera, Options options,
            out PMSDKTableFrame frame, out string error)
        {
            frame = null;
            if (!ValidateMarkers(markers, out error)) {
                return false;
            }
            PMSDKVec3d normal;
            double d, rms;
            int inliers;
            if (!TryFitPlane(planePointsCam, options, out normal, out d, out rms, out inliers, out error)) {
                return false;
            }
            int m = markers.Count;
            // Marker centres: camera ray intersected with the (depth-scaled) plane.
            PMSDKVec3d[] cam = new PMSDKVec3d[m];
            for (int i = 0; i < m; i++) {
                PMSDKVec3d ray = camera.Ray(markers[i].Pixel);
                double denom = PMSDKVec3d.Dot(normal, ray);
                if (Math.Abs(denom) < 1e-6) {
                    error = "Marker " + markers[i].Id + " is seen edge-on to the table plane.";
                    return false;
                }
                double t = -d / denom;
                if (t <= 0.0) {
                    error = "Marker " + markers[i].Id + " lies behind the table plane.";
                    return false;
                }
                cam[i] = ray * t;
            }
            // Metric scale: measured over camera-derived marker distances (least squares over all pairs).
            double num = 0.0, den = 0.0;
            for (int i = 0; i < m; i++) {
                for (int j = i + 1; j < m; j++) {
                    double measured = (markers[i].TableMm - markers[j].TableMm).Length;
                    double derived = (cam[i] - cam[j]).Length;
                    num += measured * derived;
                    den += derived * derived;
                }
            }
            if (den < 1e-9) {
                error = "Marker positions coincide in the camera image.";
                return false;
            }
            double scale = num / den;
            return Finish(markers, cam, scale, normal, d, rms, inliers, planePointsCam.Count, camera, out frame, out error);
        }

        /// <summary>C1 from an empty-table depth image (mm, camera-aligned, undistorted) and the markers.</summary>
        public static bool TrySolveFromDepth(IList<PMSDKTableMarker> markers, ushort[] depthMm, PMSDKPinhole camera, Options options,
            out PMSDKTableFrame frame, out string error)
        {
            frame = null;
            if (depthMm == null || depthMm.Length < camera.Width * camera.Height) {
                error = "Depth image does not match the camera size.";
                return false;
            }
            return TrySolve(markers, PointsFromDepth(depthMm, camera, options), camera, options, out frame, out error);
        }

        /// <summary>
        /// C1 without any depth: perspective-n-point from the four coplanar markers at their measured positions (K known,
        /// metric from the measured positions). Used as a cross-check of the depth path, and as the fallback when depth is unusable.
        /// </summary>
        public static bool TrySolveFromMarkers(IList<PMSDKTableMarker> markers, PMSDKPinhole camera, out PMSDKTableFrame frame, out string error)
        {
            frame = null;
            if (!ValidateMarkers(markers, out error)) {
                return false;
            }
            List<PMSDKVec2d> plane = new List<PMSDKVec2d>();
            List<PMSDKVec2d> pixels = new List<PMSDKVec2d>();
            foreach (PMSDKTableMarker marker in markers) {
                plane.Add(marker.TableMm);
                pixels.Add(marker.Pixel);
            }
            PMSDKPlanarPoseResult result;
            PMSDKPlanarPose.Options planar = new PMSDKPlanarPose.Options { InlierThresholdPx = 1e6, MaxRansacIterations = 1 };
            if (!PMSDKPlanarPose.TrySolve(plane, pixels, camera, planar, out result, out error)) {
                return false;
            }
            frame = new PMSDKTableFrame { Camera = camera };
            if (!frame.Complete(markers, result.Pose, out error)) {
                frame = null;
                return false;
            }
            return true;
        }

        private static bool Finish(IList<PMSDKTableMarker> markers, PMSDKVec3d[] cam, double scale, PMSDKVec3d normal, double d, double rms,
            int inliers, int planePoints, PMSDKPinhole camera, out PMSDKTableFrame frame, out string error)
        {
            frame = null;
            int m = markers.Count;
            List<PMSDKVec3d> source = new List<PMSDKVec3d>();
            List<PMSDKVec3d> target = new List<PMSDKVec3d>();
            for (int i = 0; i < m; i++) {
                source.Add(new PMSDKVec3d(markers[i].TableMm.X, markers[i].TableMm.Y, 0.0));
                target.Add(cam[i] * scale);
            }
            PMSDKRigPose camTable = PMSDKLinAlg.AbsoluteOrientation(source, target);
            PMSDKTableFrame result = new PMSDKTableFrame {
                Camera = camera,
                PlanePoints = planePoints,
                PlaneInliers = inliers,
                PlaneRmsMm = rms * scale,
                PlaneNormalCam = normal,
                PlaneDistanceCamMm = d * scale,
                DepthScaleCorrection = scale,
            };
            if (!result.Complete(markers, camTable, out error)) {
                return false;
            }
            frame = result;
            return true;
        }

        // Fills the pose-derived fields and the marker residuals (shared by the depth and marker-only paths).
        private bool Complete(IList<PMSDKTableMarker> markers, PMSDKRigPose camTable, out string error)
        {
            error = "";
            CamTable = camTable;
            TableCam = camTable.Inverse();
            // The camera must be above the table: +Z of the table frame points at the camera.
            if (TableCam.T.Z <= 0.0) {
                error = "The camera is below the table plane: the marker order or the measured positions are mirrored (the table frame must be right-handed, +Z up).";
                return false;
            }
            PMSDKVec3d nTable = new PMSDKVec3d(0, 0, 1);
            PlaneNormalCam = camTable.Rotate(nTable);
            PlaneDistanceCamMm = -PMSDKVec3d.Dot(PlaneNormalCam, camTable.T);
            int m = markers.Count;
            MarkerIds = new int[m];
            MarkerResidualMm = new double[m];
            PMSDKVec2d[] derived = new PMSDKVec2d[m];
            for (int i = 0; i < m; i++) {
                MarkerIds[i] = markers[i].Id;
                PMSDKVec3d p;
                if (!TryPixelToTable(markers[i].Pixel, Camera, 0.0, out p)) {
                    error = "Marker " + markers[i].Id + " does not hit the table plane.";
                    return false;
                }
                derived[i] = new PMSDKVec2d(p.X, p.Y);
                MarkerResidualMm[i] = (derived[i] - markers[i].TableMm).Length;
                MaxMarkerResidualMm = Math.Max(MaxMarkerResidualMm, MarkerResidualMm[i]);
            }
            for (int i = 0; i < m; i++) {
                for (int j = i + 1; j < m; j++) {
                    double measured = (markers[i].TableMm - markers[j].TableMm).Length;
                    MaxPairDistanceErrorMm = Math.Max(MaxPairDistanceErrorMm, Math.Abs((derived[i] - derived[j]).Length - measured));
                }
            }
            return true;
        }

        private static bool ValidateMarkers(IList<PMSDKTableMarker> markers, out string error)
        {
            error = "";
            if (markers == null || markers.Count < 3) {
                error = "C1 needs at least 3 (normally 4) corner markers.";
                return false;
            }
            HashSet<int> ids = new HashSet<int>();
            foreach (PMSDKTableMarker marker in markers) {
                if (!ids.Add(marker.Id)) {
                    error = "Duplicate marker id " + marker.Id + ".";
                    return false;
                }
            }
            // Not collinear: the largest triangle area spanned by the table positions.
            double area = 0.0;
            for (int i = 0; i < markers.Count; i++) {
                for (int j = i + 1; j < markers.Count; j++) {
                    for (int k = j + 1; k < markers.Count; k++) {
                        PMSDKVec2d a = markers[j].TableMm - markers[i].TableMm;
                        PMSDKVec2d b = markers[k].TableMm - markers[i].TableMm;
                        area = Math.Max(area, Math.Abs(a.X * b.Y - a.Y * b.X) * 0.5);
                    }
                }
            }
            if (area < 1000.0) {
                error = "The measured marker positions are (nearly) collinear.";
                return false;
            }
            return true;
        }

        // ------------------------------------------------------------------ use

        /// <summary>
        /// Camera pixel (undistorted) to the table-frame point where the ray meets the horizontal plane Z = planeZMm
        /// (0 = play surface; a step target is at its height). False when the ray is parallel to or behind the plane.
        /// </summary>
        public bool TryPixelToTable(PMSDKVec2d pixel, double planeZMm, out PMSDKVec3d point)
        {
            return TryPixelToTable(pixel, Camera, planeZMm, out point, CamTable);
        }

        private bool TryPixelToTable(PMSDKVec2d pixel, PMSDKPinhole camera, double planeZMm, out PMSDKVec3d point)
        {
            return TryPixelToTable(pixel, camera, planeZMm, out point, CamTable);
        }

        /// <summary>Camera pixel to table point for a given T_cam_table (static helper, used by C2).</summary>
        public static bool TryPixelToTable(PMSDKVec2d pixel, PMSDKPinhole camera, double planeZMm, out PMSDKVec3d point, PMSDKRigPose camTable)
        {
            PMSDKRigPose tableCam = camTable.Inverse();
            PMSDKVec3d origin = tableCam.T;
            PMSDKVec3d dir = tableCam.Rotate(camera.Ray(pixel));
            point = new PMSDKVec3d();
            if (Math.Abs(dir.Z) < 1e-9) {
                return false;
            }
            double t = (planeZMm - origin.Z) / dir.Z;
            if (t <= 0.0) {
                return false;
            }
            point = origin + dir * t;
            return true;
        }
    }
}
