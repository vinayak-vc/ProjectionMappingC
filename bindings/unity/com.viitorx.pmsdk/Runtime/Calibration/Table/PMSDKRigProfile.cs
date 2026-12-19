using System;
using System.Collections.Generic;
using System.IO;
using System.Text.RegularExpressions;

namespace vxpmsdk.Components
{
    /// <summary>One camera entry of the rig profile (K, distortion, model, T_cam_table).</summary>
    public sealed class PMSDKRigCamera
    {
        public string Name = "CAM_A";
        public string Sensor = "";
        public int Width;
        public int Height;
        /// <summary>Row-major 3x3.</summary>
        public double[] K = new double[9];
        /// <summary>"opencv-rational-14", "opencv-5" or "pinhole".</summary>
        public string Model = "pinhole";
        public double[] Dist = new double[0];
        /// <summary>Row-major 4x4, null when the table frame is not solved yet.</summary>
        public double[] TCamTable;
    }

    /// <summary>C3 outcome stored with a projector.</summary>
    public sealed class PMSDKRigValidation
    {
        public double MedianMm;
        public double MaxMm;
        public bool Pass;
        public int Points;
        public int Missing;
        public double MedianLimitMm = 2.0;
        public double MaxLimitMm = 3.0;
        public string CreatedUtc = "";

        public static PMSDKRigValidation From(PMSDKValidationReport report)
        {
            return new PMSDKRigValidation {
                MedianMm = report.MedianMm, MaxMm = report.MaxMm, Pass = report.Pass, Points = report.Points.Count, Missing = report.Missing,
                MedianLimitMm = report.MedianThresholdMm, MaxLimitMm = report.MaxThresholdMm, CreatedUtc = report.CreatedUtc,
            };
        }
    }

    public sealed class PMSDKRigProjector
    {
        public string Id = "P1";
        public string Model = "";
        public int Width = 1920;
        public int Height = 1080;
        public double[] K = new double[9];
        public double[] Dist = new double[] { 0, 0 };
        /// <summary>Row-major 4x4 (p_proj = T * p_table).</summary>
        public double[] TProjTable;
        public double? ReprojRmsPx;
        public PMSDKRigValidation Validation;
    }

    /// <summary>
    /// The rig calibration profile, schema <c>pmartgen.rig/1</c> (PMArtGen schemas/rig.schema.json). All transforms are
    /// T_a_b: p_b = T_a_b * p_a, row-major 4x4, mm. Camera and projector frames are OpenCV; the table frame is
    /// origin at the play-surface centre, +X to the A end, +Y across, +Z up.
    /// </summary>
    public sealed class PMSDKRigProfile
    {
        public const string SchemaId = "pmartgen.rig/1";
        private static readonly Regex RigIdPattern = new Regex("^[a-z0-9][a-z0-9-]*$");

        public string Schema = SchemaId;
        public string RigId = "";
        public string CreatedUtc = "";
        public bool Synthetic;
        public string Notes;
        public string SdkVersion;
        public double PlayWidthMm;
        public double PlayHeightMm;
        public double[] PlaneInCam;
        public List<double[]> CornerMarkersMm = new List<double[]>();
        public List<PMSDKRigCamera> Cameras = new List<PMSDKRigCamera>();
        public List<PMSDKRigProjector> Projectors = new List<PMSDKRigProjector>();
        /// <summary>Play-area polygon in the table frame (mm), at least 3 vertices.</summary>
        public List<double[]> PlayArea = new List<double[]>();
        public double? ReadabilityCellMm;
        public double? ReadabilityPxNeeded;
        public string ReadabilityGrid;
        /// <summary>Opaque health block (C6), carried through unchanged.</summary>
        public PMSDKJsonObject Health;

        public static bool IsValidRigId(string id)
        {
            return !string.IsNullOrEmpty(id) && RigIdPattern.IsMatch(id);
        }

        /// <summary>Rectangle of the play surface as the default play area (counter-clockwise from the -X,-Y corner, like the sample profile).</summary>
        public void SetDefaultPlayArea()
        {
            double hw = PlayWidthMm * 0.5, hh = PlayHeightMm * 0.5;
            PlayArea = new List<double[]> { new[] { -hw, -hh }, new[] { hw, -hh }, new[] { hw, hh }, new[] { -hw, hh } };
        }

        public static double[] KMatrix(PMSDKPinhole p)
        {
            return new[] { p.Fx, 0.0, p.Cx, 0.0, p.Fy, p.Cy, 0.0, 0.0, 1.0 };
        }

        public PMSDKRigCamera AddCamera(string name, string sensor, PMSDKPinhole pinhole, string model, double[] dist, PMSDKTableFrame frame)
        {
            PMSDKRigCamera camera = new PMSDKRigCamera {
                Name = name, Sensor = sensor, Width = pinhole.Width, Height = pinhole.Height, K = KMatrix(pinhole), Model = model,
                Dist = dist ?? new double[0], TCamTable = frame != null ? frame.CamTable.ToMatrix() : null,
            };
            Cameras.Add(camera);
            return camera;
        }

        public PMSDKRigProjector AddProjector(string id, string model, PMSDKPinhole pinhole, PMSDKTablePoseResult pose, PMSDKValidationReport validation)
        {
            PMSDKRigProjector projector = new PMSDKRigProjector {
                Id = id, Model = model, Width = pinhole.Width, Height = pinhole.Height, K = KMatrix(pinhole),
                TProjTable = pose.ProjTable.ToMatrix(), ReprojRmsPx = pose.ReprojRmsPx,
                Validation = validation != null ? PMSDKRigValidation.From(validation) : null,
            };
            Projectors.Add(projector);
            return projector;
        }

        /// <summary>The pose of a stored projector as a transform.</summary>
        public static PMSDKRigPose Pose(double[] matrix)
        {
            return PMSDKRigPose.FromMatrix(matrix);
        }
    }

    /// <summary>C4: writes and reloads <c>rig_calibration.json</c> (schema <c>pmartgen.rig/1</c>).</summary>
    public static class PMSDKRigProfileExport
    {
        public const string FileName = "rig_calibration.json";

        /// <summary>The conventional location <c>&lt;root&gt;/config/rigs/&lt;rigId&gt;/rig_calibration.json</c>.</summary>
        public static string DefaultPath(string repoRoot, string rigId)
        {
            return Path.Combine(Path.Combine(Path.Combine(Path.Combine(repoRoot, "config"), "rigs"), rigId), FileName);
        }

        public static void Write(string path, PMSDKRigProfile profile)
        {
            string dir = Path.GetDirectoryName(path);
            if (!string.IsNullOrEmpty(dir)) {
                Directory.CreateDirectory(dir);
            }
            string json = ToJson(profile);
            string tmp = path + ".tmp." + Guid.NewGuid().ToString("N");
            try {
                File.WriteAllText(tmp, json, new System.Text.UTF8Encoding(false));
                if (File.Exists(path)) {
                    File.Replace(tmp, path, null);
                } else {
                    File.Move(tmp, path);
                }
            } finally {
                if (File.Exists(tmp)) {
                    try { File.Delete(tmp); } catch { }
                }
            }
        }

        public static PMSDKRigProfile Load(string path)
        {
            return FromJson(File.ReadAllText(path));
        }

        // ------------------------------------------------------------------ write

        public static string ToJson(PMSDKRigProfile p)
        {
            string problem = Validate(p);
            if (problem != null) {
                throw new InvalidOperationException("Rig profile is not exportable: " + problem);
            }
            PMSDKJsonObject root = new PMSDKJsonObject();
            root["schema"] = PMSDKRigProfile.SchemaId;
            root["rigId"] = p.RigId;
            root["createdUtc"] = p.CreatedUtc;
            if (p.Synthetic) {
                root["synthetic"] = true;
            }
            if (!string.IsNullOrEmpty(p.Notes)) {
                root["notes"] = p.Notes;
            }
            if (!string.IsNullOrEmpty(p.SdkVersion)) {
                root["sdkVersion"] = p.SdkVersion;
            }
            PMSDKJsonObject table = new PMSDKJsonObject();
            table["playSurfaceMm"] = Numbers(new[] { p.PlayWidthMm, p.PlayHeightMm });
            if (p.PlaneInCam != null) {
                table["planeInCam"] = Numbers(p.PlaneInCam);
            }
            if (p.CornerMarkersMm.Count > 0) {
                List<object> markers = new List<object>();
                foreach (double[] m in p.CornerMarkersMm) {
                    markers.Add(Numbers(m));
                }
                table["cornerMarkersMm"] = markers;
            }
            root["table"] = table;
            PMSDKJsonObject cameras = new PMSDKJsonObject();
            foreach (PMSDKRigCamera c in p.Cameras) {
                PMSDKJsonObject o = new PMSDKJsonObject();
                if (!string.IsNullOrEmpty(c.Sensor)) {
                    o["sensor"] = c.Sensor;
                }
                o["size"] = Numbers(new double[] { c.Width, c.Height });
                o["K"] = Matrix(c.K, 3);
                o["model"] = c.Model;
                o["dist"] = Numbers(c.Dist);
                if (c.TCamTable != null) {
                    o["T_cam_table"] = Matrix(c.TCamTable, 4);
                }
                cameras[c.Name] = o;
            }
            root["cameras"] = cameras;
            List<object> projectors = new List<object>();
            foreach (PMSDKRigProjector pr in p.Projectors) {
                PMSDKJsonObject o = new PMSDKJsonObject();
                o["id"] = pr.Id;
                if (!string.IsNullOrEmpty(pr.Model)) {
                    o["model"] = pr.Model;
                }
                o["size"] = Numbers(new double[] { pr.Width, pr.Height });
                o["K"] = Matrix(pr.K, 3);
                o["dist"] = Numbers(pr.Dist);
                o["T_proj_table"] = Matrix(pr.TProjTable, 4);
                o["reprojRmsPx"] = pr.ReprojRmsPx.HasValue ? (object)pr.ReprojRmsPx.Value : null;
                if (pr.Validation != null) {
                    PMSDKJsonObject v = new PMSDKJsonObject();
                    v["medianMm"] = pr.Validation.MedianMm;
                    v["maxMm"] = pr.Validation.MaxMm;
                    v["pass"] = pr.Validation.Pass;
                    v["points"] = (double)pr.Validation.Points;
                    v["missing"] = (double)pr.Validation.Missing;
                    v["medianLimitMm"] = pr.Validation.MedianLimitMm;
                    v["maxLimitMm"] = pr.Validation.MaxLimitMm;
                    v["createdUtc"] = pr.Validation.CreatedUtc;
                    o["validation"] = v;
                } else {
                    o["validation"] = null;
                }
                projectors.Add(o);
            }
            root["projectors"] = projectors;
            List<object> area = new List<object>();
            foreach (double[] v in p.PlayArea) {
                area.Add(Numbers(v));
            }
            root["playArea"] = area;
            if (p.ReadabilityCellMm.HasValue || p.ReadabilityPxNeeded.HasValue || p.ReadabilityGrid != null) {
                PMSDKJsonObject r = new PMSDKJsonObject();
                if (p.ReadabilityCellMm.HasValue) {
                    r["cellMm"] = p.ReadabilityCellMm.Value;
                }
                if (p.ReadabilityPxNeeded.HasValue) {
                    r["pxNeeded"] = p.ReadabilityPxNeeded.Value;
                }
                r["grid"] = p.ReadabilityGrid;
                root["readability"] = r;
            }
            if (p.Health != null) {
                root["health"] = p.Health;
            }
            return PMSDKJson.Serialize(root, true) + "\n";
        }

        /// <summary>Null when the profile can be exported, else what is wrong.</summary>
        public static string Validate(PMSDKRigProfile p)
        {
            if (!PMSDKRigProfile.IsValidRigId(p.RigId)) {
                return "rigId must match ^[a-z0-9][a-z0-9-]*$ (got '" + p.RigId + "')";
            }
            if (string.IsNullOrEmpty(p.CreatedUtc)) {
                return "createdUtc is empty";
            }
            if (!(p.PlayWidthMm > 0.0) || !(p.PlayHeightMm > 0.0)) {
                return "table.playSurfaceMm must be positive";
            }
            if (p.Cameras.Count == 0) {
                return "at least one camera is required";
            }
            if (p.Projectors.Count == 0) {
                return "at least one projector is required";
            }
            if (p.PlayArea.Count < 3) {
                return "playArea needs at least 3 vertices";
            }
            foreach (PMSDKRigCamera c in p.Cameras) {
                if (c.K == null || c.K.Length != 9 || c.Dist == null || c.Dist.Length > 14 || c.Width < 1 || c.Height < 1) {
                    return "camera " + c.Name + ": bad K / dist / size";
                }
                if (c.Model != "opencv-rational-14" && c.Model != "opencv-5" && c.Model != "pinhole") {
                    return "camera " + c.Name + ": unknown model '" + c.Model + "'";
                }
                if (c.TCamTable != null && c.TCamTable.Length != 16) {
                    return "camera " + c.Name + ": T_cam_table must have 16 values";
                }
            }
            foreach (PMSDKRigProjector pr in p.Projectors) {
                if (string.IsNullOrEmpty(pr.Id) || pr.K == null || pr.K.Length != 9 || pr.TProjTable == null || pr.TProjTable.Length != 16 ||
                    pr.Dist == null || pr.Dist.Length > 5 || pr.Width < 1 || pr.Height < 1) {
                    return "projector " + pr.Id + ": bad id / K / dist / size / T_proj_table";
                }
            }
            return null;
        }

        private static List<object> Numbers(double[] values)
        {
            List<object> list = new List<object>();
            foreach (double v in values) {
                list.Add(v);
            }
            return list;
        }

        private static List<object> Matrix(double[] values, int n)
        {
            List<object> rows = new List<object>();
            for (int r = 0; r < n; r++) {
                List<object> row = new List<object>();
                for (int c = 0; c < n; c++) {
                    row.Add(values[r * n + c]);
                }
                rows.Add(row);
            }
            return rows;
        }

        // ------------------------------------------------------------------ read

        public static PMSDKRigProfile FromJson(string json)
        {
            PMSDKJsonObject root = PMSDKJson.Parse(json) as PMSDKJsonObject;
            if (root == null) {
                throw new FormatException("The rig profile is not a JSON object.");
            }
            string schema = Str(root["schema"]);
            if (schema != PMSDKRigProfile.SchemaId) {
                throw new FormatException("Unsupported rig schema '" + schema + "' (expected " + PMSDKRigProfile.SchemaId + ").");
            }
            PMSDKRigProfile p = new PMSDKRigProfile {
                RigId = Str(root["rigId"]), CreatedUtc = Str(root["createdUtc"]), Synthetic = root["synthetic"] is bool && (bool)root["synthetic"],
                Notes = Str(root["notes"]), SdkVersion = Str(root["sdkVersion"]),
            };
            PMSDKJsonObject table = Obj(root["table"], "table");
            double[] play = Nums(table["playSurfaceMm"], "table.playSurfaceMm");
            if (play.Length != 2) {
                throw new FormatException("table.playSurfaceMm needs 2 values.");
            }
            p.PlayWidthMm = play[0];
            p.PlayHeightMm = play[1];
            if (table["planeInCam"] != null) {
                p.PlaneInCam = Nums(table["planeInCam"], "table.planeInCam");
            }
            List<object> markers = table["cornerMarkersMm"] as List<object>;
            if (markers != null) {
                foreach (object m in markers) {
                    p.CornerMarkersMm.Add(Nums(m, "table.cornerMarkersMm"));
                }
            }
            PMSDKJsonObject cameras = Obj(root["cameras"], "cameras");
            foreach (string name in cameras.Keys) {
                PMSDKJsonObject o = Obj(cameras[name], "cameras." + name);
                double[] size = Nums(o["size"], "size");
                PMSDKRigCamera c = new PMSDKRigCamera {
                    Name = name, Sensor = Str(o["sensor"]) ?? "", Width = (int)size[0], Height = (int)size[1], K = Flat(o["K"], 3, "K"),
                    Model = Str(o["model"]), Dist = Nums(o["dist"], "dist"),
                };
                if (o["T_cam_table"] != null) {
                    c.TCamTable = Flat(o["T_cam_table"], 4, "T_cam_table");
                }
                p.Cameras.Add(c);
            }
            List<object> projectors = root["projectors"] as List<object>;
            if (projectors == null) {
                throw new FormatException("projectors is missing.");
            }
            foreach (object item in projectors) {
                PMSDKJsonObject o = Obj(item, "projectors[]");
                double[] size = Nums(o["size"], "size");
                PMSDKRigProjector pr = new PMSDKRigProjector {
                    Id = Str(o["id"]), Model = Str(o["model"]) ?? "", Width = (int)size[0], Height = (int)size[1], K = Flat(o["K"], 3, "K"),
                    Dist = Nums(o["dist"], "dist"), TProjTable = Flat(o["T_proj_table"], 4, "T_proj_table"),
                };
                if (o["reprojRmsPx"] is double) {
                    pr.ReprojRmsPx = (double)o["reprojRmsPx"];
                }
                PMSDKJsonObject v = o["validation"] as PMSDKJsonObject;
                if (v != null) {
                    pr.Validation = new PMSDKRigValidation {
                        MedianMm = Num(v["medianMm"]), MaxMm = Num(v["maxMm"]), Pass = v["pass"] is bool && (bool)v["pass"],
                        Points = (int)Num(v["points"]), Missing = (int)Num(v["missing"]), MedianLimitMm = Num(v["medianLimitMm"], 2.0),
                        MaxLimitMm = Num(v["maxLimitMm"], 3.0), CreatedUtc = Str(v["createdUtc"]) ?? "",
                    };
                }
                p.Projectors.Add(pr);
            }
            List<object> area = root["playArea"] as List<object>;
            if (area == null) {
                throw new FormatException("playArea is missing.");
            }
            foreach (object v in area) {
                p.PlayArea.Add(Nums(v, "playArea"));
            }
            PMSDKJsonObject read = root["readability"] as PMSDKJsonObject;
            if (read != null) {
                if (read["cellMm"] is double) {
                    p.ReadabilityCellMm = (double)read["cellMm"];
                }
                if (read["pxNeeded"] is double) {
                    p.ReadabilityPxNeeded = (double)read["pxNeeded"];
                }
                p.ReadabilityGrid = Str(read["grid"]);
            }
            p.Health = root["health"] as PMSDKJsonObject;
            return p;
        }

        private static string Str(object v)
        {
            return v as string;
        }

        private static double Num(object v)
        {
            return Num(v, 0.0);
        }

        private static double Num(object v, double fallback)
        {
            return v is double ? (double)v : fallback;
        }

        private static PMSDKJsonObject Obj(object v, string what)
        {
            PMSDKJsonObject o = v as PMSDKJsonObject;
            if (o == null) {
                throw new FormatException(what + " is missing or not an object.");
            }
            return o;
        }

        private static double[] Nums(object v, string what)
        {
            List<object> list = v as List<object>;
            if (list == null) {
                throw new FormatException(what + " is missing or not an array.");
            }
            double[] r = new double[list.Count];
            for (int i = 0; i < r.Length; i++) {
                if (!(list[i] is double)) {
                    throw new FormatException(what + " must hold numbers.");
                }
                r[i] = (double)list[i];
            }
            return r;
        }

        private static double[] Flat(object v, int n, string what)
        {
            List<object> rows = v as List<object>;
            if (rows == null || rows.Count != n) {
                throw new FormatException(what + " must be a " + n + "x" + n + " matrix.");
            }
            double[] r = new double[n * n];
            for (int i = 0; i < n; i++) {
                double[] row = Nums(rows[i], what);
                if (row.Length != n) {
                    throw new FormatException(what + " row " + i + " must have " + n + " values.");
                }
                Array.Copy(row, 0, r, i * n, n);
            }
            return r;
        }
    }
}
