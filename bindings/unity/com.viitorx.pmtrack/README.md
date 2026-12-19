# com.viitorx.pmtrack

Unity binding for `PMTrackSDK` (tabletop card, book, and mold tracker).

- `Runtime/PMTrackNative.cs`: P/Invoke declarations matching the frozen v1 C API (`include/PMTrack/C_API/Types.h`, `TrackerAPI.h`).
- `Runtime/TrackingTypes.cs`, `Runtime/ITrackingSource.cs`: Managed tracking contracts (`ViitorX.PMTrack`).
- `Tests/Editor/PMTrackMarshallingTests.cs`: Struct size, field offset, and enum value assertions.
