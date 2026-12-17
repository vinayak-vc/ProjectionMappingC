#pragma once

// PMTRACK_API marks symbols that are part of PMTrackSDK's public binary interface.
// - Building PMTrackSDK as a DLL/shared library: define PMTRACK_EXPORTS (done by CMake).
// - Consuming PMTrackSDK as a static library: define PMTRACK_STATIC (propagated by CMake).
//
// PMTrackSDK is an independent module/DLL (docs/decisions.md D-060), following the HoloTrack
// and oakcam conventions: its own export macro, its own C ABI, no link to pmsdk.
#if defined(PMTRACK_STATIC)
    #define PMTRACK_API
#elif defined(_WIN32)
    #if defined(PMTRACK_EXPORTS)
        #define PMTRACK_API __declspec(dllexport)
    #else
        #define PMTRACK_API __declspec(dllimport)
    #endif
#else
    #define PMTRACK_API __attribute__((visibility("default")))
#endif
