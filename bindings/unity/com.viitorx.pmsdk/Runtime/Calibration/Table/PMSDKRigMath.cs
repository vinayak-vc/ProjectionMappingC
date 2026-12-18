using System;
using System.Collections.Generic;

namespace vxpmsdk.Components
{
    // Double-precision geometry for the table calibration (C1-C4). The table calibration chains several
    // rigid transforms and must reproduce them exactly after a JSON round trip, so it does not use the
    // float-based UnityEngine types.
    //
    // Conventions (PMArtGen plan section 2):
    //   * T_a_b maps points FROM frame a INTO frame b:  p_b = T_a_b * p_a   (row-major 4x4, mm).
    //   * Table frame T: mm, origin at the play-surface centre, +X to the table's "A" end, +Y across, +Z up.
    //   * Camera and projector frames: OpenCV (+X right, +Y down, +Z forward); pixel origin is top-left.
    //   * The older SDK code uses projector raster positions 0..1 with y UP; see PMSDKPinhole.RasterToPixel.

    public struct PMSDKVec2d
    {
        public double X;
        public double Y;

        public PMSDKVec2d(double x, double y)
        {
            X = x;
            Y = y;
        }

        public double Length
        {
            get { return Math.Sqrt(X * X + Y * Y); }
        }

        public static PMSDKVec2d operator -(PMSDKVec2d a, PMSDKVec2d b)
        {
            return new PMSDKVec2d(a.X - b.X, a.Y - b.Y);
        }

        public override string ToString()
        {
            return "(" + X.ToString("0.###") + ", " + Y.ToString("0.###") + ")";
        }
    }

    public struct PMSDKVec3d
    {
        public double X;
        public double Y;
        public double Z;

        public PMSDKVec3d(double x, double y, double z)
        {
            X = x;
            Y = y;
            Z = z;
        }

        public double Length
        {
            get { return Math.Sqrt(X * X + Y * Y + Z * Z); }
        }

        public PMSDKVec3d Normalized
        {
            get
            {
                double l = Length;
                return l > 0.0 ? new PMSDKVec3d(X / l, Y / l, Z / l) : this;
            }
        }

        public static PMSDKVec3d operator +(PMSDKVec3d a, PMSDKVec3d b) { return new PMSDKVec3d(a.X + b.X, a.Y + b.Y, a.Z + b.Z); }
        public static PMSDKVec3d operator -(PMSDKVec3d a, PMSDKVec3d b) { return new PMSDKVec3d(a.X - b.X, a.Y - b.Y, a.Z - b.Z); }
        public static PMSDKVec3d operator *(PMSDKVec3d a, double s) { return new PMSDKVec3d(a.X * s, a.Y * s, a.Z * s); }
        public static PMSDKVec3d operator *(double s, PMSDKVec3d a) { return new PMSDKVec3d(a.X * s, a.Y * s, a.Z * s); }

        public static double Dot(PMSDKVec3d a, PMSDKVec3d b) { return a.X * b.X + a.Y * b.Y + a.Z * b.Z; }

        public static PMSDKVec3d Cross(PMSDKVec3d a, PMSDKVec3d b)
        {
            return new PMSDKVec3d(a.Y * b.Z - a.Z * b.Y, a.Z * b.X - a.X * b.Z, a.X * b.Y - a.Y * b.X);
        }

        public override string ToString()
        {
            return "(" + X.ToString("0.###") + ", " + Y.ToString("0.###") + ", " + Z.ToString("0.###") + ")";
        }
    }

    /// <summary>
    /// Pinhole camera or projector model with square or non-square pixels, no distortion (cameras are
    /// undistorted before use; the SMX projector's distortion is negligible, D-053). Pixels are top-left, y down.
    /// </summary>
    public struct PMSDKPinhole
    {
        public double Fx;
        public double Fy;
        public double Cx;
        public double Cy;
        public int Width;
        public int Height;

        public PMSDKPinhole(double fx, double fy, double cx, double cy, int width, int height)
        {
            Fx = fx;
            Fy = fy;
            Cx = cx;
            Cy = cy;
            Width = width;
            Height = height;
        }

        /// <summary>Projector: square pixels, cx = W/2, f and cy from the fixed / learned lens (raster pixels, y down).</summary>
        public static PMSDKPinhole ProjectorFromLens(double focalPx, double principalY, int width, int height)
        {
            return new PMSDKPinhole(focalPx, focalPx, width * 0.5, principalY, width, height);
        }

        public static PMSDKPinhole FromCamera(PMSDKCameraIntrinsics intrinsics, int width, int height)
        {
            return new PMSDKPinhole(intrinsics.Fx, intrinsics.Fy, intrinsics.Cx, intrinsics.Cy, width, height);
        }

        /// <summary>Unit-depth ray (x/z, y/z, 1) through an (undistorted) pixel.</summary>
        public PMSDKVec3d Ray(PMSDKVec2d pixel)
        {
            return new PMSDKVec3d((pixel.X - Cx) / Fx, (pixel.Y - Cy) / Fy, 1.0);
        }

        /// <summary>Pixel of a point in the camera/projector frame; false when it is not in front.</summary>
        public bool Project(PMSDKVec3d p, out PMSDKVec2d pixel)
        {
            if (p.Z <= 1e-9) {
                pixel = new PMSDKVec2d(double.NaN, double.NaN);
                return false;
            }
            pixel = new PMSDKVec2d(Fx * p.X / p.Z + Cx, Fy * p.Y / p.Z + Cy);
            return true;
        }

        public bool Contains(PMSDKVec2d pixel)
        {
            return pixel.X >= 0.0 && pixel.Y >= 0.0 && pixel.X < Width && pixel.Y < Height;
        }

        /// <summary>
        /// SDK projector raster (0..1, y UP, as used by the older calibration code) to a top-left pixel.
        /// This is the one place where the y flip lives: v = (1 - ry) * H.
        /// </summary>
        public PMSDKVec2d RasterToPixel(double rx, double ry)
        {
            return new PMSDKVec2d(rx * Width, (1.0 - ry) * Height);
        }

        /// <summary>Top-left pixel to the SDK raster (0..1, y UP).</summary>
        public void PixelToRaster(PMSDKVec2d pixel, out double rx, out double ry)
        {
            rx = pixel.X / Width;
            ry = 1.0 - pixel.Y / Height;
        }
    }

    /// <summary>Rigid transform p' = R p + t, R row-major 3x3, t in mm. As a matrix it is T_from_to.</summary>
    public sealed class PMSDKRigPose
    {
        public double[] R = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        public PMSDKVec3d T;

        public static PMSDKRigPose Identity()
        {
            return new PMSDKRigPose();
        }

        public PMSDKRigPose Clone()
        {
            return new PMSDKRigPose { R = (double[])R.Clone(), T = T };
        }

        public PMSDKVec3d Apply(PMSDKVec3d p)
        {
            return new PMSDKVec3d(R[0] * p.X + R[1] * p.Y + R[2] * p.Z + T.X,
                R[3] * p.X + R[4] * p.Y + R[5] * p.Z + T.Y,
                R[6] * p.X + R[7] * p.Y + R[8] * p.Z + T.Z);
        }

        /// <summary>Rotation only (directions).</summary>
        public PMSDKVec3d Rotate(PMSDKVec3d d)
        {
            return new PMSDKVec3d(R[0] * d.X + R[1] * d.Y + R[2] * d.Z, R[3] * d.X + R[4] * d.Y + R[5] * d.Z, R[6] * d.X + R[7] * d.Y + R[8] * d.Z);
        }

        public PMSDKRigPose Inverse()
        {
            double[] rt = { R[0], R[3], R[6], R[1], R[4], R[7], R[2], R[5], R[8] };
            PMSDKRigPose inv = new PMSDKRigPose { R = rt };
            inv.T = inv.Rotate(T) * -1.0;
            return inv;
        }

        /// <summary>a * b: applies b first, then a. T_proj_table = T_cam_table composed as Multiply(T_proj_cam, T_cam_table).</summary>
        public static PMSDKRigPose Multiply(PMSDKRigPose a, PMSDKRigPose b)
        {
            double[] r = new double[9];
            for (int i = 0; i < 3; i++) {
                for (int j = 0; j < 3; j++) {
                    r[i * 3 + j] = a.R[i * 3] * b.R[j] + a.R[i * 3 + 1] * b.R[3 + j] + a.R[i * 3 + 2] * b.R[6 + j];
                }
            }
            return new PMSDKRigPose { R = r, T = a.Apply(b.T) };
        }

        /// <summary>Row-major 4x4.</summary>
        public double[] ToMatrix()
        {
            return new double[] {
                R[0], R[1], R[2], T.X,
                R[3], R[4], R[5], T.Y,
                R[6], R[7], R[8], T.Z,
                0, 0, 0, 1,
            };
        }

        public static PMSDKRigPose FromMatrix(double[] m)
        {
            if (m == null || m.Length != 16) {
                throw new ArgumentException("A 4x4 matrix needs 16 values.");
            }
            return new PMSDKRigPose { R = new[] { m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10] }, T = new PMSDKVec3d(m[3], m[7], m[11]) };
        }

        /// <summary>Rotation exp([w]x) (Rodrigues), w in radians.</summary>
        public static double[] ExpSo3(double wx, double wy, double wz)
        {
            double theta = Math.Sqrt(wx * wx + wy * wy + wz * wz);
            double a;
            double b;
            if (theta < 1e-9) {
                a = 1.0 - theta * theta / 6.0;
                b = 0.5 - theta * theta / 24.0;
            } else {
                a = Math.Sin(theta) / theta;
                b = (1.0 - Math.Cos(theta)) / (theta * theta);
            }
            // R = I + a [w]x + b [w]x^2
            double xx = wx * wx, yy = wy * wy, zz = wz * wz, xy = wx * wy, xz = wx * wz, yz = wy * wz;
            return new[] {
                1.0 + b * (-yy - zz), -a * wz + b * xy, a * wy + b * xz,
                a * wz + b * xy, 1.0 + b * (-xx - zz), -a * wx + b * yz,
                -a * wy + b * xz, a * wx + b * yz, 1.0 + b * (-xx - yy),
            };
        }

        /// <summary>Angle in degrees of the rotation taking a to b.</summary>
        public static double RotationDifferenceDeg(PMSDKRigPose a, PMSDKRigPose b)
        {
            // trace(Ra^T Rb)
            double trace = 0.0;
            for (int i = 0; i < 3; i++) {
                for (int j = 0; j < 3; j++) {
                    trace += a.R[i * 3 + j] * b.R[i * 3 + j];
                }
            }
            double c = Math.Max(-1.0, Math.Min(1.0, (trace - 1.0) * 0.5));
            return Math.Acos(c) * 180.0 / Math.PI;
        }

        public static double TranslationDifferenceMm(PMSDKRigPose a, PMSDKRigPose b)
        {
            return (a.T - b.T).Length;
        }

        /// <summary>Row-major 3x3 multiply helper.</summary>
        internal static double[] Mul3(double[] a, double[] b)
        {
            double[] r = new double[9];
            for (int i = 0; i < 3; i++) {
                for (int j = 0; j < 3; j++) {
                    r[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j];
                }
            }
            return r;
        }
    }

    /// <summary>Small dense linear algebra (Gaussian elimination, Jacobi eigenvalues, Horn's absolute orientation).</summary>
    public static class PMSDKLinAlg
    {
        /// <summary>Solves A x = b (A n x n row-major, destroyed). False when singular.</summary>
        public static bool Solve(double[,] a, double[] b, out double[] x)
        {
            int n = b.Length;
            x = new double[n];
            for (int col = 0; col < n; col++) {
                int pivot = col;
                double best = Math.Abs(a[col, col]);
                for (int r = col + 1; r < n; r++) {
                    if (Math.Abs(a[r, col]) > best) {
                        best = Math.Abs(a[r, col]);
                        pivot = r;
                    }
                }
                if (best < 1e-300) {
                    return false;
                }
                if (pivot != col) {
                    for (int c = 0; c < n; c++) {
                        double t = a[col, c];
                        a[col, c] = a[pivot, c];
                        a[pivot, c] = t;
                    }
                    double tb = b[col];
                    b[col] = b[pivot];
                    b[pivot] = tb;
                }
                for (int r = col + 1; r < n; r++) {
                    double f = a[r, col] / a[col, col];
                    if (f == 0.0) {
                        continue;
                    }
                    for (int c = col; c < n; c++) {
                        a[r, c] -= f * a[col, c];
                    }
                    b[r] -= f * b[col];
                }
            }
            for (int r = n - 1; r >= 0; r--) {
                double s = b[r];
                for (int c = r + 1; c < n; c++) {
                    s -= a[r, c] * x[c];
                }
                x[r] = s / a[r, r];
            }
            return true;
        }

        /// <summary>Cyclic Jacobi eigen-decomposition of a symmetric matrix. Eigenvectors are the columns of v.</summary>
        public static void SymmetricEigen(double[,] a, out double[] values, out double[,] v)
        {
            int n = a.GetLength(0);
            double[,] m = (double[,])a.Clone();
            v = new double[n, n];
            for (int i = 0; i < n; i++) {
                v[i, i] = 1.0;
            }
            for (int sweep = 0; sweep < 100; sweep++) {
                double off = 0.0;
                for (int p = 0; p < n - 1; p++) {
                    for (int q = p + 1; q < n; q++) {
                        off += m[p, q] * m[p, q];
                    }
                }
                if (off < 1e-30) {
                    break;
                }
                for (int p = 0; p < n - 1; p++) {
                    for (int q = p + 1; q < n; q++) {
                        if (Math.Abs(m[p, q]) < 1e-300) {
                            continue;
                        }
                        double theta = (m[q, q] - m[p, p]) / (2.0 * m[p, q]);
                        double t = Math.Sign(theta == 0.0 ? 1.0 : theta) / (Math.Abs(theta) + Math.Sqrt(theta * theta + 1.0));
                        double c = 1.0 / Math.Sqrt(t * t + 1.0);
                        double s = t * c;
                        for (int k = 0; k < n; k++) {
                            double mkp = m[k, p];
                            double mkq = m[k, q];
                            m[k, p] = c * mkp - s * mkq;
                            m[k, q] = s * mkp + c * mkq;
                        }
                        for (int k = 0; k < n; k++) {
                            double mpk = m[p, k];
                            double mqk = m[q, k];
                            m[p, k] = c * mpk - s * mqk;
                            m[q, k] = s * mpk + c * mqk;
                        }
                        for (int k = 0; k < n; k++) {
                            double vkp = v[k, p];
                            double vkq = v[k, q];
                            v[k, p] = c * vkp - s * vkq;
                            v[k, q] = s * vkp + c * vkq;
                        }
                    }
                }
            }
            values = new double[n];
            for (int i = 0; i < n; i++) {
                values[i] = m[i, i];
            }
        }

        /// <summary>
        /// Horn (1987): the rotation R maximising trace(R S) with S = sum a b^T (S[i,j] = sum a_i b_j), i.e. the R
        /// minimising sum |R a - b|^2. Always a proper rotation (det +1).
        /// </summary>
        public static double[] RotationFromCrossCovariance(double[] s)
        {
            double sxx = s[0], sxy = s[1], sxz = s[2];
            double syx = s[3], syy = s[4], syz = s[5];
            double szx = s[6], szy = s[7], szz = s[8];
            double[,] n = {
                { sxx + syy + szz, syz - szy, szx - sxz, sxy - syx },
                { syz - szy, sxx - syy - szz, sxy + syx, szx + sxz },
                { szx - sxz, sxy + syx, -sxx + syy - szz, syz + szy },
                { sxy - syx, szx + sxz, syz + szy, -sxx - syy + szz },
            };
            double[] values;
            double[,] vectors;
            SymmetricEigen(n, out values, out vectors);
            int best = 0;
            for (int i = 1; i < 4; i++) {
                if (values[i] > values[best]) {
                    best = i;
                }
            }
            double w = vectors[0, best], x = vectors[1, best], y = vectors[2, best], z = vectors[3, best];
            double norm = Math.Sqrt(w * w + x * x + y * y + z * z);
            w /= norm; x /= norm; y /= norm; z /= norm;
            return new[] {
                1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y),
                2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x),
                2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y),
            };
        }

        /// <summary>The proper rotation closest (Frobenius) to a general 3x3 matrix m (row-major).</summary>
        public static double[] NearestRotation(double[] m)
        {
            // maximise trace(R^T M) = trace(R S) with S = M^T.
            double[] s = { m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8] };
            return RotationFromCrossCovariance(s);
        }

        /// <summary>Rigid transform (no scale) taking source points onto target points in the least-squares sense.</summary>
        public static PMSDKRigPose AbsoluteOrientation(IList<PMSDKVec3d> source, IList<PMSDKVec3d> target)
        {
            int n = source.Count;
            PMSDKVec3d cs = new PMSDKVec3d();
            PMSDKVec3d ct = new PMSDKVec3d();
            for (int i = 0; i < n; i++) {
                cs = cs + source[i];
                ct = ct + target[i];
            }
            cs = cs * (1.0 / n);
            ct = ct * (1.0 / n);
            double[] s = new double[9];
            for (int i = 0; i < n; i++) {
                PMSDKVec3d a = source[i] - cs;
                PMSDKVec3d b = target[i] - ct;
                s[0] += a.X * b.X; s[1] += a.X * b.Y; s[2] += a.X * b.Z;
                s[3] += a.Y * b.X; s[4] += a.Y * b.Y; s[5] += a.Y * b.Z;
                s[6] += a.Z * b.X; s[7] += a.Z * b.Y; s[8] += a.Z * b.Z;
            }
            PMSDKRigPose pose = new PMSDKRigPose { R = RotationFromCrossCovariance(s) };
            pose.T = ct - pose.Rotate(cs);
            return pose;
        }

        public static double Median(IList<double> values)
        {
            if (values == null || values.Count == 0) {
                return double.NaN;
            }
            double[] sorted = new double[values.Count];
            values.CopyTo(sorted, 0);
            Array.Sort(sorted);
            int n = sorted.Length;
            return n % 2 == 1 ? sorted[n / 2] : 0.5 * (sorted[n / 2 - 1] + sorted[n / 2]);
        }
    }
}
