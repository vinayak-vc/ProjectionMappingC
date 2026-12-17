using System;
using System.Collections.Generic;

namespace vxpmsdk.Components
{
    /// <summary>Result of a planar pose solve (see <see cref="PMSDKPlanarPose"/>).</summary>
    public sealed class PMSDKPlanarPoseResult
    {
        /// <summary>Maps plane points (x, y, 0) into the camera/projector frame.</summary>
        public PMSDKRigPose Pose;
        /// <summary>Reprojection error over the inliers, standard 2D RMS: sqrt(mean(du^2 + dv^2)), pixels.</summary>
        public double RmsPx;
        /// <summary>Per-axis RMS: sqrt(mean(du^2 + dv^2) / 2) = RmsPx / sqrt 2 (the figure comparable with per-axis pixel noise).</summary>
        public double RmsPerAxisPx;
        public int Inliers;
        public int Total;
        public bool[] InlierMask;

        public double InlierRatio
        {
            get { return Total > 0 ? (double)Inliers / Total : 0.0; }
        }
    }

    /// <summary>
    /// Pose of a pinhole camera/projector with KNOWN intrinsics from points on a plane (z = 0 in the plane frame):
    /// normalised-DLT homography per RANSAC sample, decomposed with K, then Levenberg-Marquardt on the
    /// reprojection error with the lens fixed. PnP is valid for coplanar points when K is known.
    /// </summary>
    public static class PMSDKPlanarPose
    {
        public sealed class Options
        {
            /// <summary>Inlier threshold, pixels.</summary>
            public double InlierThresholdPx = 2.0;
            public int MaxRansacIterations = 1000;
            public int MinRansacIterations = 60;
            public int Seed = 20261218;
            public int LmIterations = 60;
        }

        public static bool TrySolve(IList<PMSDKVec2d> planeXY, IList<PMSDKVec2d> pixels, PMSDKPinhole k, Options options,
            out PMSDKPlanarPoseResult result, out string error)
        {
            result = null;
            error = "";
            if (planeXY == null || pixels == null || planeXY.Count != pixels.Count || planeXY.Count < 4) {
                error = "Planar pose needs at least 4 point correspondences.";
                return false;
            }
            options = options ?? new Options();
            int n = planeXY.Count;
            double[] px = new double[n], py = new double[n], ux = new double[n], uy = new double[n];
            for (int i = 0; i < n; i++) {
                px[i] = planeXY[i].X;
                py[i] = planeXY[i].Y;
                ux[i] = pixels[i].X;
                uy[i] = pixels[i].Y;
            }
            double thr2 = options.InlierThresholdPx * options.InlierThresholdPx;
            Random random = new Random(options.Seed);
            PMSDKRigPose best = null;
            double bestCost = double.MaxValue;
            int bestInliers = 0;
            int required = options.MaxRansacIterations;
            int[] sample = new int[4];
            for (int iter = 0; iter < required && iter < options.MaxRansacIterations; iter++) {
                if (n == 4) {
                    sample = new[] { 0, 1, 2, 3 };
                } else {
                    for (int s = 0; s < 4; s++) {
                        bool unique;
                        do {
                            sample[s] = random.Next(n);
                            unique = true;
                            for (int q = 0; q < s; q++) {
                                if (sample[q] == sample[s]) {
                                    unique = false;
                                }
                            }
                        } while (!unique);
                    }
                }
                PMSDKRigPose candidate;
                if (!PoseFromHomographySample(px, py, ux, uy, sample, k, out candidate)) {
                    if (n == 4) {
                        break;
                    }
                    continue;
                }
                double cost = 0.0;
                int inliers = 0;
                for (int i = 0; i < n; i++) {
                    double e2 = ReprojectionError2(candidate, k, px[i], py[i], ux[i], uy[i]);
                    if (e2 < thr2) {
                        inliers++;
                        cost += e2;
                    } else {
                        cost += thr2;
                    }
                }
                if (cost < bestCost) {
                    bestCost = cost;
                    best = candidate;
                    bestInliers = inliers;
                    double w = Math.Max(1e-3, (double)inliers / n);
                    double needed = Math.Log(1.0 - 0.9999) / Math.Log(1.0 - Math.Pow(w, 4));
                    required = (int)Math.Min(options.MaxRansacIterations, Math.Max(options.MinRansacIterations, needed));
                }
                if (n == 4) {
                    break;
                }
            }
            if (best == null || bestInliers < 4) {
                error = "Planar pose: no consistent solution (check the lens and the correspondences).";
                return false;
            }

            bool[] mask = new bool[n];
            PMSDKRigPose pose = best;
            int count = 0;
            for (int round = 0; round < 3; round++) {
                count = 0;
                for (int i = 0; i < n; i++) {
                    mask[i] = ReprojectionError2(pose, k, px[i], py[i], ux[i], uy[i]) < thr2;
                    if (mask[i]) {
                        count++;
                    }
                }
                if (count < 4) {
                    error = "Planar pose: too few inliers after refinement.";
                    return false;
                }
                pose = Refine(pose, k, px, py, ux, uy, mask, options.LmIterations);
            }
            double sum = 0.0;
            count = 0;
            for (int i = 0; i < n; i++) {
                double e2 = ReprojectionError2(pose, k, px[i], py[i], ux[i], uy[i]);
                mask[i] = e2 < thr2;
                if (mask[i]) {
                    sum += e2;
                    count++;
                }
            }
            double rms = Math.Sqrt(sum / count);
            result = new PMSDKPlanarPoseResult {
                Pose = pose,
                RmsPx = rms,
                RmsPerAxisPx = rms / Math.Sqrt(2.0),
                Inliers = count,
                Total = n,
                InlierMask = mask,
            };
            return true;
        }

        /// <summary>Squared reprojection error (pixels^2) of plane point (x, y, 0); huge when behind the camera.</summary>
        public static double ReprojectionError2(PMSDKRigPose pose, PMSDKPinhole k, double x, double y, double u, double v)
        {
            double[] r = pose.R;
            double xc = r[0] * x + r[1] * y + pose.T.X;
            double yc = r[3] * x + r[4] * y + pose.T.Y;
            double zc = r[6] * x + r[7] * y + pose.T.Z;
            if (zc <= 1e-9) {
                return 1e18;
            }
            double du = k.Fx * xc / zc + k.Cx - u;
            double dv = k.Fy * yc / zc + k.Cy - v;
            return du * du + dv * dv;
        }

        // ------------------------------------------------------------------ homography -> pose

        private static bool PoseFromHomographySample(double[] px, double[] py, double[] ux, double[] uy, int[] idx, PMSDKPinhole k, out PMSDKRigPose pose)
        {
            pose = null;
            double[] h;
            if (!Homography(px, py, ux, uy, idx, out h)) {
                return false;
            }
            // B = K^-1 H
            double[] b = new double[9];
            for (int c = 0; c < 3; c++) {
                b[c] = (h[c] - k.Cx * h[6 + c]) / k.Fx;
                b[3 + c] = (h[3 + c] - k.Cy * h[6 + c]) / k.Fy;
                b[6 + c] = h[6 + c];
            }
            PMSDKVec3d b1 = new PMSDKVec3d(b[0], b[3], b[6]);
            PMSDKVec3d b2 = new PMSDKVec3d(b[1], b[4], b[7]);
            PMSDKVec3d b3 = new PMSDKVec3d(b[2], b[5], b[8]);
            double l1 = b1.Length, l2 = b2.Length;
            if (l1 < 1e-12 || l2 < 1e-12) {
                return false;
            }
            double lambda = 2.0 / (l1 + l2);
            if (b3.Z < 0.0) {
                lambda = -lambda;
            }
            PMSDKVec3d r1 = b1 * lambda, r2 = b2 * lambda, t = b3 * lambda;
            PMSDKVec3d r3 = PMSDKVec3d.Cross(r1, r2);
            double[] m = { r1.X, r2.X, r3.X, r1.Y, r2.Y, r3.Y, r1.Z, r2.Z, r3.Z };
            pose = new PMSDKRigPose { R = PMSDKLinAlg.NearestRotation(m), T = t };
            return t.Z > 1e-9 && !double.IsNaN(t.X + t.Y + t.Z);
        }

        // Normalised DLT homography mapping (px, py) -> (ux, uy) over the sampled indices.
        private static bool Homography(double[] px, double[] py, double[] ux, double[] uy, int[] idx, out double[] h)
        {
            h = null;
            int n = idx.Length;
            double scx = 0, scy = 0, dcx = 0, dcy = 0;
            for (int i = 0; i < n; i++) {
                scx += px[idx[i]]; scy += py[idx[i]]; dcx += ux[idx[i]]; dcy += uy[idx[i]];
            }
            scx /= n; scy /= n; dcx /= n; dcy /= n;
            double sd = 0, dd = 0;
            for (int i = 0; i < n; i++) {
                sd += Math.Sqrt(Sq(px[idx[i]] - scx) + Sq(py[idx[i]] - scy));
                dd += Math.Sqrt(Sq(ux[idx[i]] - dcx) + Sq(uy[idx[i]] - dcy));
            }
            sd /= n; dd /= n;
            if (sd < 1e-9 || dd < 1e-9) {
                return false;
            }
            double ss = Math.Sqrt(2.0) / sd, ds = Math.Sqrt(2.0) / dd;
            double[,] ata = new double[9, 9];
            double[] r1 = new double[9], r2 = new double[9];
            for (int i = 0; i < n; i++) {
                double x = (px[idx[i]] - scx) * ss, y = (py[idx[i]] - scy) * ss;
                double u = (ux[idx[i]] - dcx) * ds, v = (uy[idx[i]] - dcy) * ds;
                r1[0] = -x; r1[1] = -y; r1[2] = -1; r1[3] = 0; r1[4] = 0; r1[5] = 0; r1[6] = u * x; r1[7] = u * y; r1[8] = u;
                r2[0] = 0; r2[1] = 0; r2[2] = 0; r2[3] = -x; r2[4] = -y; r2[5] = -1; r2[6] = v * x; r2[7] = v * y; r2[8] = v;
                for (int a = 0; a < 9; a++) {
                    for (int b = 0; b < 9; b++) {
                        ata[a, b] += r1[a] * r1[b] + r2[a] * r2[b];
                    }
                }
            }
            double[] values;
            double[,] vectors;
            PMSDKLinAlg.SymmetricEigen(ata, out values, out vectors);
            int smallest = 0;
            for (int i = 1; i < 9; i++) {
                if (values[i] < values[smallest]) {
                    smallest = i;
                }
            }
            double[] hn = new double[9];
            for (int i = 0; i < 9; i++) {
                hn[i] = vectors[i, smallest];
            }
            // H = Tdst^-1 * Hn * Tsrc, Tsrc = [[s,0,-s cx],[0,s,-s cy],[0,0,1]], Tdst^-1 = [[1/s',0,cx'],[0,1/s',cy'],[0,0,1]]
            double[] tsrc = { ss, 0, -ss * scx, 0, ss, -ss * scy, 0, 0, 1 };
            double[] tdstInv = { 1.0 / ds, 0, dcx, 0, 1.0 / ds, dcy, 0, 0, 1 };
            h = PMSDKRigPose.Mul3(tdstInv, PMSDKRigPose.Mul3(hn, tsrc));
            return true;
        }

        private static double Sq(double v)
        {
            return v * v;
        }

        // ------------------------------------------------------------------ Levenberg-Marquardt

        /// <summary>Refines the pose on the masked points (lens fixed). Analytic Jacobian, left-multiplicative update.</summary>
        public static PMSDKRigPose Refine(PMSDKRigPose start, PMSDKPinhole k, double[] px, double[] py, double[] ux, double[] uy, bool[] mask, int iterations)
        {
            PMSDKRigPose pose = start.Clone();
            double lambda = 1e-3;
            double cost = Cost(pose, k, px, py, ux, uy, mask);
            for (int it = 0; it < iterations; it++) {
                double[,] jtj = new double[6, 6];
                double[] jtr = new double[6];
                double[] jrow = new double[6];
                for (int i = 0; i < px.Length; i++) {
                    if (!mask[i]) {
                        continue;
                    }
                    double[] r = pose.R;
                    double x = r[0] * px[i] + r[1] * py[i] + pose.T.X;
                    double y = r[3] * px[i] + r[4] * py[i] + pose.T.Y;
                    double z = r[6] * px[i] + r[7] * py[i] + pose.T.Z;
                    if (z <= 1e-9) {
                        continue;
                    }
                    double iz = 1.0 / z;
                    double resU = k.Fx * x * iz + k.Cx - ux[i];
                    double resV = k.Fy * y * iz + k.Cy - uy[i];
                    // d(pixel)/d(Xc)
                    double a0 = k.Fx * iz, a2 = -k.Fx * x * iz * iz;
                    double b1 = k.Fy * iz, b2 = -k.Fy * y * iz * iz;
                    // d(Xc)/d(w) = -[Xc]x = [[0, z, -y], [-z, 0, x], [y, -x, 0]]; d(Xc)/d(t) = I
                    for (int row = 0; row < 2; row++) {
                        double g0, g1, g2;
                        if (row == 0) {
                            g0 = a0; g1 = 0; g2 = a2;
                        } else {
                            g0 = 0; g1 = b1; g2 = b2;
                        }
                        jrow[0] = g1 * -z + g2 * y;
                        jrow[1] = g0 * z + g2 * -x;
                        jrow[2] = g0 * -y + g1 * x;
                        jrow[3] = g0;
                        jrow[4] = g1;
                        jrow[5] = g2;
                        double res = row == 0 ? resU : resV;
                        for (int a = 0; a < 6; a++) {
                            jtr[a] += jrow[a] * res;
                            for (int b = a; b < 6; b++) {
                                jtj[a, b] += jrow[a] * jrow[b];
                            }
                        }
                    }
                }
                for (int a = 0; a < 6; a++) {
                    for (int b = 0; b < a; b++) {
                        jtj[a, b] = jtj[b, a];
                    }
                }
                bool improved = false;
                for (int attempt = 0; attempt < 12; attempt++) {
                    double[,] damped = (double[,])jtj.Clone();
                    double[] rhs = new double[6];
                    for (int a = 0; a < 6; a++) {
                        damped[a, a] += lambda * Math.Max(jtj[a, a], 1e-9);
                        rhs[a] = -jtr[a];
                    }
                    double[] delta;
                    if (!PMSDKLinAlg.Solve(damped, rhs, out delta)) {
                        lambda *= 10.0;
                        continue;
                    }
                    PMSDKRigPose trial = ApplyDelta(pose, delta);
                    double trialCost = Cost(trial, k, px, py, ux, uy, mask);
                    if (trialCost < cost) {
                        double change = cost - trialCost;
                        pose = trial;
                        cost = trialCost;
                        lambda = Math.Max(lambda * 0.3, 1e-12);
                        improved = true;
                        double step = Math.Abs(delta[0]) + Math.Abs(delta[1]) + Math.Abs(delta[2]) + 1e-3 * (Math.Abs(delta[3]) + Math.Abs(delta[4]) + Math.Abs(delta[5]));
                        if (step < 1e-12 || change < 1e-14 * Math.Max(cost, 1.0)) {
                            return pose;
                        }
                        break;
                    }
                    lambda *= 10.0;
                }
                if (!improved) {
                    break;
                }
            }
            return pose;
        }

        private static PMSDKRigPose ApplyDelta(PMSDKRigPose pose, double[] d)
        {
            double[] dr = PMSDKRigPose.ExpSo3(d[0], d[1], d[2]);
            PMSDKRigPose delta = new PMSDKRigPose { R = dr, T = new PMSDKVec3d(d[3], d[4], d[5]) };
            return PMSDKRigPose.Multiply(delta, pose);
        }

        private static double Cost(PMSDKRigPose pose, PMSDKPinhole k, double[] px, double[] py, double[] ux, double[] uy, bool[] mask)
        {
            double c = 0.0;
            for (int i = 0; i < px.Length; i++) {
                if (mask[i]) {
                    c += ReprojectionError2(pose, k, px[i], py[i], ux[i], uy[i]);
                }
            }
            return c;
        }
    }
}
