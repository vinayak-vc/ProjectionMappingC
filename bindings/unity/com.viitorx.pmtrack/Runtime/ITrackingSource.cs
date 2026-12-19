namespace ViitorX.PMTrack
{
    /// <summary>
    /// A producer of tracking snapshots: real hardware, replay or the simulator. Experiences never
    /// know which one is active (plan design rule 3).
    /// </summary>
    public interface ITrackingSource
    {
        /// <summary>
        /// Returns the latest snapshot. True when one exists. The same snapshot (same <c>seq</c>) may
        /// be returned repeatedly: consumers de-duplicate by <c>seq</c>.
        /// </summary>
        bool TryGetSnapshot(out TrackingSnapshot s);

        /// <summary>Current statistics.</summary>
        TrackingStats Stats { get; }

        /// <summary>Short display name, e.g. "Simulator".</summary>
        string Name { get; }
    }
}
