using System;
using System.Collections.Generic;

namespace ViitorX.PMTrack
{
    /// <summary>Object class. Values match <c>pmt_class_t</c> in the C API (plan 3.6).</summary>
    public enum ObjectClass { Card = 0, Book = 1, Mold = 2 }

    /// <summary>Track state. Values match <c>pmt_state_t</c> in the C API (plan 3.6).</summary>
    public enum ObjectState { Appearing = 0, Moving = 1, Settling = 2, Placed = 3, Occluded = 4, Lifted = 5, Removed = 6 }

    /// <summary>Source state. Values are framework-local; wire codes are mapped explicitly (docs/06 §3).</summary>
    public enum TrackingState { Stopped = 0, Tracking = 1, DeviceLost = 2, ReplayEnded = 3 }

    /// <summary>
    /// One tracked object. Pose is in the TABLE frame: millimetres, origin at table centre,
    /// +X long axis, +Y across, theta counter-clockwise seen from above (plan section 2).
    /// </summary>
    [Serializable]
    public struct TrackedObject
    {
        public int trackId;
        public string typeId;
        public int instanceId;
        public int team;
        public ObjectClass cls;
        public ObjectState state;
        public float xMm, yMm, thetaDeg, vxMmS, vyMmS, confidence;
        public long deviceTimestampUs;
    }

    /// <summary>
    /// A consistent set of objects at one instant. Sources may reuse one instance between calls:
    /// consumers must read it immediately and not keep a reference.
    /// </summary>
    public sealed class TrackingSnapshot
    {
        public long seq;
        public long deviceTimestampUs;
        public IReadOnlyList<TrackedObject> objects;

        public TrackingSnapshot() { objects = Array.Empty<TrackedObject>(); }

        public TrackingSnapshot(long seq, long deviceTimestampUs, IReadOnlyList<TrackedObject> objects)
        {
            this.seq = seq;
            this.deviceTimestampUs = deviceTimestampUs;
            this.objects = objects;
        }
    }

    /// <summary>
    /// Exact footprint outline of a tracked object (SKIN-01, /pm/v1/outline): a simple polygon, counter-clockwise seen
    /// from above, in the object's LOCAL frame (mm, origin at the reported x/y, +X along the reported theta). Immutable;
    /// a new instance replaces it when the shape changes (<see cref="Version"/> changes).
    /// </summary>
    public sealed class ObjectOutline
    {
        /// <summary>Track the outline belongs to.</summary>
        public readonly int TrackId;
        /// <summary>Changes whenever the outline changes.</summary>
        public readonly int Version;
        /// <summary>x0, y0, x1, y1, ... (mm, local frame). At least 3 points.</summary>
        public readonly float[] PointsXY;

        /// <summary>Creates an outline; <paramref name="xy"/> is copied.</summary>
        public ObjectOutline(int trackId, int version, float[] xy)
        {
            if (xy == null || xy.Length < 6 || xy.Length % 2 != 0) throw new ArgumentException("an outline needs at least 3 x/y points", nameof(xy));
            TrackId = trackId; Version = version; PointsXY = (float[])xy.Clone();
        }

        /// <summary>Number of points.</summary>
        public int Count => PointsXY.Length / 2;
    }

    /// <summary>Optional interface of sources that report exact object outlines (the OSC source).</summary>
    public interface IOutlineSource
    {
        /// <summary>Latest outline of a track. False when it has none (cards, depth-only objects, older services).</summary>
        bool TryGetOutline(int trackId, out ObjectOutline outline);
    }

    /// <summary>Per-source statistics for the HUD and diagnostics.</summary>
    public struct TrackingStats
    {
        /// <summary><see cref="statusFlags"/> bit: calibration drift (/pm/v1/status, docs/06 §3).</summary>
        public const int FlagCalibDrift = 1;
        /// <summary><see cref="statusFlags"/> bit: low depth coverage (sunlight?).</summary>
        public const int FlagLowDepth = 2;
        /// <summary><see cref="statusFlags"/> bit: tracker overloaded.</summary>
        public const int FlagOverload = 4;

        public float snapshotFps;
        public int objectCount;
        public long droppedSnapshots;
        public float latencyMs;
        public TrackingState state;
        public float perceptionMs;
        public float depthFps;
        public float irFps;
        /// <summary>Frames dropped by the device, as reported by the service or native tracker.</summary>
        public int deviceDroppedFrames;
        /// <summary>Raw wire deviceState: 0 stopped, 1 running, 2 replay ended, 3 device lost (docs/06 §3).</summary>
        public int deviceState;
        /// <summary>Bit field of <see cref="FlagCalibDrift"/> (1), <see cref="FlagLowDepth"/> (2), <see cref="FlagOverload"/> (4).</summary>
        public int statusFlags;
    }
}
