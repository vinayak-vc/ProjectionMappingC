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

    /// <summary>Per-source statistics for the HUD and diagnostics.</summary>
    public struct TrackingStats
    {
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
    }
}
