using System;
using System.Collections.Generic;
using System.IO;
using UnityEngine;

namespace vxpmsdk.Components
{
    /// <summary>One validation crosshair: a target point in the table frame (Z = height above the play surface, 0 for the cloth).</summary>
    [Serializable]
    public sealed class PMSDKValidationTarget
    {
        public string Id;
        public double X;
        public double Y;
        public double Z;
        /// <summary>True for the optional step-target points (raised Z).</summary>
        public bool OnStep;
    }

    /// <summary>Residual of one crosshair: measured landing minus target, table mm.</summary>
    [Serializable]
    public sealed class PMSDKValidationPoint
    {
        public string Id;
        public double TargetX;
        public double TargetY;
        public double TargetZ;
        public bool Measured;
        public double MeasuredX;
        public double MeasuredY;
        public double DxMm;
        public double DyMm;
        public double ResidualMm;
        /// <summary>Projector raster position the crosshair was drawn at (0..1, y up, the SDK convention).</summary>
        public double RasterX;
        public double RasterY;
    }

    /// <summary>C3 report: per-point residuals, median and max, PASS/FAIL (JSON and PNG, like the SurfaceReports).</summary>
    [Serializable]
    public sealed class PMSDKValidationReport
    {
        public string CreatedUtc = "";
        public string Projector = "";
        public double MedianThresholdMm = 2.0;
        public double MaxThresholdMm = 3.0;
        public List<PMSDKValidationPoint> Points = new List<PMSDKValidationPoint>();
        public int Measured;
        public int Missing;
        public double MedianMm;
        public double MaxMm;
        public double MeanMm;
        public bool Pass;
        public string Verdict = "";
        public double PlayWidthMm;
        public double PlayHeightMm;

        public string Describe()
        {
            return "alignment " + Verdict + ": median " + MedianMm.ToString("0.00") + " mm (limit " + MedianThresholdMm.ToString("0.0") + "), max " +
                   MaxMm.ToString("0.00") + " mm (limit " + MaxThresholdMm.ToString("0.0") + "), " + Measured + "/" + Points.Count + " points measured";
        }
    }

    /// <summary>
    /// C3: validation of the projector pose. 15 crosshairs (a 5 x 3 grid inside the play area, plus optional points on a
    /// step target) are drawn at the projector pixels that T_proj_table says land on known table points; the camera
    /// measures where they actually land (camera pixel -> table mm through C1) and the residual per point is reported.
    /// Limits (plan D-5): median at most 2 mm, max at most 3 mm.
    /// </summary>
    public static class PMSDKTableValidation
    {
        /// <summary>5 x 3 grid inside the play surface (margin from the rails), then <paramref name="extra"/> (e.g. step-target points).</summary>
        public static List<PMSDKValidationTarget> GenerateTargets(double playWidthMm, double playHeightMm, int columns, int rows, double marginMm,
            IList<PMSDKValidationTarget> extra)
        {
            List<PMSDKValidationTarget> targets = new List<PMSDKValidationTarget>();
            double halfW = playWidthMm * 0.5 - marginMm;
            double halfH = playHeightMm * 0.5 - marginMm;
            for (int r = 0; r < rows; r++) {
                for (int c = 0; c < columns; c++) {
                    double fx = columns > 1 ? (double)c / (columns - 1) : 0.5;
                    double fy = rows > 1 ? (double)r / (rows - 1) : 0.5;
                    targets.Add(new PMSDKValidationTarget {
                        Id = "G" + (r * columns + c + 1),
                        X = -halfW + 2.0 * halfW * fx,
                        Y = -halfH + 2.0 * halfH * fy,
                        Z = 0.0,
                    });
                }
            }
            if (extra != null) {
                foreach (PMSDKValidationTarget t in extra) {
                    targets.Add(t);
                }
            }
            return targets;
        }

        /// <summary>Default 15-point grid: 5 x 3, 100 mm in from the play-surface edge.</summary>
        public static List<PMSDKValidationTarget> GenerateDefaultTargets(double playWidthMm, double playHeightMm)
        {
            return GenerateTargets(playWidthMm, playHeightMm, 5, 3, 100.0, null);
        }

        /// <summary>
        /// Projector pixel (top-left origin, y down) at which the crosshair for a table point must be drawn so that it lands
        /// on the point: p_proj = T_proj_table * p_table, then the projector pinhole. False when behind the lens or off the raster.
        /// </summary>
        public static bool TryProjectorPixel(PMSDKRigPose projTable, PMSDKPinhole projector, double x, double y, double z, out PMSDKVec2d pixel)
        {
            PMSDKVec3d p = projTable.Apply(new PMSDKVec3d(x, y, z));
            return projector.Project(p, out pixel) && projector.Contains(pixel);
        }

        /// <summary>The same position in the SDK raster convention (0..1, y UP): what the older raster-based drawing code expects.</summary>
        public static bool TryProjectorRaster(PMSDKRigPose projTable, PMSDKPinhole projector, double x, double y, double z, out double rx, out double ry)
        {
            PMSDKVec2d pixel;
            rx = ry = double.NaN;
            if (!TryProjectorPixel(projTable, projector, x, y, z, out pixel)) {
                return false;
            }
            projector.PixelToRaster(pixel, out rx, out ry);
            return true;
        }

        /// <summary>Camera pixel (undistorted) of a crosshair centre to table mm on the plane at the target's height (C1).</summary>
        public static bool TryLandingOnTable(PMSDKTableFrame frame, PMSDKVec2d cameraPixel, double targetZ, out double x, out double y)
        {
            PMSDKVec3d p;
            x = y = double.NaN;
            if (!frame.TryPixelToTable(cameraPixel, targetZ, out p)) {
                return false;
            }
            x = p.X;
            y = p.Y;
            return true;
        }

        /// <summary>
        /// Builds the report. <paramref name="measuredLandingMm"/> has one entry per target; an entry with NaN means the
        /// crosshair was not found (counts as missing and fails the validation).
        /// </summary>
        public static PMSDKValidationReport Evaluate(IList<PMSDKValidationTarget> targets, IList<PMSDKVec2d> measuredLandingMm, PMSDKRigPose projTable,
            PMSDKPinhole projector, string projectorId, double playWidthMm, double playHeightMm, double medianLimitMm, double maxLimitMm)
        {
            PMSDKValidationReport report = new PMSDKValidationReport {
                CreatedUtc = DateTime.UtcNow.ToString("o"),
                Projector = projectorId,
                MedianThresholdMm = medianLimitMm,
                MaxThresholdMm = maxLimitMm,
                PlayWidthMm = playWidthMm,
                PlayHeightMm = playHeightMm,
            };
            List<double> residuals = new List<double>();
            double sum = 0.0;
            for (int i = 0; i < targets.Count; i++) {
                PMSDKValidationTarget t = targets[i];
                PMSDKValidationPoint point = new PMSDKValidationPoint { Id = t.Id, TargetX = t.X, TargetY = t.Y, TargetZ = t.Z };
                if (projTable != null) {
                    double rx, ry;
                    if (TryProjectorRaster(projTable, projector, t.X, t.Y, t.Z, out rx, out ry)) {
                        point.RasterX = rx;
                        point.RasterY = ry;
                    }
                }
                PMSDKVec2d m = measuredLandingMm != null && i < measuredLandingMm.Count ? measuredLandingMm[i] : new PMSDKVec2d(double.NaN, double.NaN);
                if (!double.IsNaN(m.X + m.Y)) {
                    point.Measured = true;
                    point.MeasuredX = m.X;
                    point.MeasuredY = m.Y;
                    point.DxMm = m.X - t.X;
                    point.DyMm = m.Y - t.Y;
                    point.ResidualMm = Math.Sqrt(point.DxMm * point.DxMm + point.DyMm * point.DyMm);
                    residuals.Add(point.ResidualMm);
                    sum += point.ResidualMm;
                    report.Measured++;
                } else {
                    report.Missing++;
                }
                report.Points.Add(point);
            }
            if (residuals.Count > 0) {
                report.MedianMm = PMSDKLinAlg.Median(residuals);
                report.MaxMm = 0.0;
                foreach (double r in residuals) {
                    report.MaxMm = Math.Max(report.MaxMm, r);
                }
                report.MeanMm = sum / residuals.Count;
            }
            report.Pass = report.Missing == 0 && report.Measured > 0 && report.MedianMm <= medianLimitMm && report.MaxMm <= maxLimitMm;
            report.Verdict = report.Pass ? "PASS" : "FAIL";
            return report;
        }

        public static PMSDKValidationReport Evaluate(IList<PMSDKValidationTarget> targets, IList<PMSDKVec2d> measuredLandingMm, PMSDKRigPose projTable,
            PMSDKPinhole projector, string projectorId, double playWidthMm, double playHeightMm)
        {
            return Evaluate(targets, measuredLandingMm, projTable, projector, projectorId, playWidthMm, playHeightMm, 2.0, 3.0);
        }

        // ------------------------------------------------------------------ report files

        /// <summary>Writes <c>validation_report.json</c> and <c>validation_report.png</c> into the folder (SurfaceReports style).</summary>
        public static void WriteReport(string folder, PMSDKValidationReport report)
        {
            Directory.CreateDirectory(folder);
            File.WriteAllText(Path.Combine(folder, "validation_report.json"), JsonUtility.ToJson(report, true));
            File.WriteAllBytes(Path.Combine(folder, "validation_report.png"), RenderPng(report, 960, 520, 25f));
        }

        /// <summary>Plan view of the play surface: targets as crosses, residuals as lines magnified by <paramref name="residualMagnification"/>.</summary>
        public static byte[] RenderPng(PMSDKValidationReport report, int width, int height, float residualMagnification)
        {
            Texture2D texture = new Texture2D(width, height, TextureFormat.RGBA32, false);
            try {
                Color32[] pixels = new Color32[width * height];
                Color32 background = new Color32(24, 26, 30, 255);
                for (int i = 0; i < pixels.Length; i++) {
                    pixels[i] = background;
                }
                double pw = report.PlayWidthMm > 0.0 ? report.PlayWidthMm : 2235.0;
                double ph = report.PlayHeightMm > 0.0 ? report.PlayHeightMm : 1118.0;
                double scale = Math.Min((width - 80) / pw, (height - 110) / ph);
                double cx = width * 0.5;
                double cy = (height - 30) * 0.5 + 30.0;
                Func<double, double, Vector2> toPx = delegate(double x, double y) {
                    // texture rows grow upwards: table +Y is up on screen
                    return new Vector2((float)(cx + x * scale), (float)(cy + y * scale));
                };
                Color32 rail = new Color32(90, 100, 120, 255);
                DrawLine(pixels, width, height, toPx(-pw / 2, -ph / 2), toPx(pw / 2, -ph / 2), rail);
                DrawLine(pixels, width, height, toPx(pw / 2, -ph / 2), toPx(pw / 2, ph / 2), rail);
                DrawLine(pixels, width, height, toPx(pw / 2, ph / 2), toPx(-pw / 2, ph / 2), rail);
                DrawLine(pixels, width, height, toPx(-pw / 2, ph / 2), toPx(-pw / 2, -ph / 2), rail);
                Color32 good = new Color32(80, 220, 120, 255);
                Color32 bad = new Color32(240, 90, 80, 255);
                Color32 white = new Color32(230, 230, 230, 255);
                foreach (PMSDKValidationPoint p in report.Points) {
                    Vector2 target = toPx(p.TargetX, p.TargetY);
                    DrawLine(pixels, width, height, target + new Vector2(-6, 0), target + new Vector2(6, 0), white);
                    DrawLine(pixels, width, height, target + new Vector2(0, -6), target + new Vector2(0, 6), white);
                    if (!p.Measured) {
                        DrawLine(pixels, width, height, target + new Vector2(-9, -9), target + new Vector2(9, 9), bad);
                        DrawLine(pixels, width, height, target + new Vector2(-9, 9), target + new Vector2(9, -9), bad);
                        continue;
                    }
                    Vector2 end = target + new Vector2((float)p.DxMm, (float)p.DyMm) * (float)(scale * residualMagnification);
                    DrawLine(pixels, width, height, target, end, p.ResidualMm <= report.MaxThresholdMm ? good : bad);
                }
                // Verdict bar: green / red strip along the top, length = median / limit.
                Color32 bar = report.Pass ? good : bad;
                int barLength = (int)(Math.Min(1.0, report.MedianThresholdMm > 0.0 ? report.MedianMm / report.MedianThresholdMm : 1.0) * (width - 40));
                for (int y = height - 24; y < height - 10; y++) {
                    for (int x = 20; x < 20 + Math.Max(2, barLength); x++) {
                        pixels[y * width + x] = bar;
                    }
                }
                texture.SetPixels32(pixels);
                texture.Apply(false);
                return texture.EncodeToPNG();
            } finally {
                if (Application.isPlaying) {
                    UnityEngine.Object.Destroy(texture);
                } else {
                    UnityEngine.Object.DestroyImmediate(texture);
                }
            }
        }

        private static void DrawLine(Color32[] pixels, int width, int height, Vector2 a, Vector2 b, Color32 color)
        {
            int steps = Mathf.Max(1, Mathf.CeilToInt(Vector2.Distance(a, b)));
            for (int i = 0; i <= steps; i++) {
                Vector2 p = Vector2.Lerp(a, b, (float)i / steps);
                int x = Mathf.RoundToInt(p.x);
                // Unity texture row 0 is the bottom, so a larger row is higher on screen: table +Y is up.
                int y = Mathf.RoundToInt(p.y);
                if (x >= 0 && x < width && y >= 0 && y < height) {
                    pixels[y * width + x] = color;
                }
            }
        }
    }
}
