# PMTrackOak: the DepthAI plugin of PMTrack (M2-01). The only PMTrack binary that links depthai-core.
# Build with  -DPMTRACK_BUILD_OAK_PLUGIN=ON -DCMAKE_PREFIX_PATH=<depthai-core v2.32 package dir> (D-018, D-033).
# Deploy PMTrackOak.dll and depthai-core.dll next to PMTrackService.exe (or the Unity plugin folder).
find_package(depthai CONFIG REQUIRED)

add_library(pmtrack_oak SHARED OakPlugin.cpp)
target_link_libraries(pmtrack_oak PRIVATE depthai::core)
target_include_directories(pmtrack_oak PRIVATE ${PROJECT_SOURCE_DIR}/include)
pmsdk_apply_compiler_options(pmtrack_oak)
set_target_properties(pmtrack_oak PROPERTIES
    OUTPUT_NAME "PMTrackOak"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

# depthai-core's API passes std::string/std::vector across its DLL boundary: share the dynamic CRT with
# the prebuilt depthai-core (/MD), not the presets' static one. The C ABI to PMTrack carries no C++ types.
set_target_properties(pmtrack_oak PROPERTIES
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

# Hardware smoke test (not a CTest: needs the device and exclusive access; close OAK Viewer first).
add_executable(pmtrack_oak_smoke OakSmoke.cpp)
target_include_directories(pmtrack_oak_smoke PRIVATE ${PROJECT_SOURCE_DIR}/include)
target_link_libraries(pmtrack_oak_smoke PRIVATE pmtrack_core)
pmsdk_apply_compiler_options(pmtrack_oak_smoke)
add_dependencies(pmtrack_oak_smoke pmtrack_oak)
