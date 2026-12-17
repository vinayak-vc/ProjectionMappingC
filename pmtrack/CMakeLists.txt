# PMTrackSDK — tabletop perception module (OAK camera -> tracked objects) for PMArtGen.
# Independent product/DLL (docs/decisions.md D-060), modelled on holotrack/: its own target and
# output name, no link to pmsdk. The skeleton depends on the standard library only (no DepthAI,
# no OpenCV); those arrive with the device and perception cards.
#
# M1-08/M2-xx additions: nlohmann-json (rig profile + catalogue parsing) and threads. No DepthAI and no
# OpenCV yet (D-061: own header-only lens model).
#
# Layout: `pmtrack_core` (static, all C++ logic, unit-testable) is linked into `pmtrack` (the exported
# C API in src/C_API). Tests link both; tools link the core only.

find_package(nlohmann_json CONFIG REQUIRED)
find_package(Threads REQUIRED)
find_package(OpenCV REQUIRED COMPONENTS core imgproc) # perception: morphology, components, minAreaRect (D-063)
find_package(ZLIB REQUIRED) # session payloads (zlib is already pulled in by opencv4)

add_library(pmtrack_core STATIC
    src/Calib/RigProfile.cpp
    src/Calib/TableFrame.cpp
    src/Calib/ReadabilityMap.cpp
    src/Catalog/Catalog.cpp
    src/Core/Log.cpp
    src/Perception/ArmFilter.cpp
    src/Perception/BookFit.cpp
    src/Perception/DepthChannel.cpp
    src/Perception/DepthPerception.cpp
    src/Perception/TrackAssigner.cpp
    src/Pipeline/Frame.cpp
    src/Pipeline/ReplayFrameSource.cpp
    src/Record/Session.cpp
    src/Record/SessionRecorder.cpp
    src/Pipeline/FrameRing.cpp
    src/Pipeline/SnapshotBuffer.cpp
    src/Pipeline/StatsCollector.cpp
    src/Pipeline/SyntheticFrameSource.cpp
    src/Pipeline/TrackerCore.cpp)
target_include_directories(pmtrack_core PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>)
target_link_libraries(pmtrack_core PUBLIC Threads::Threads PRIVATE nlohmann_json::nlohmann_json ZLIB::ZLIB opencv_core opencv_imgproc)
pmsdk_apply_compiler_options(pmtrack_core)
set_target_properties(pmtrack_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(pmtrack)
add_library(PMTrack::pmtrack ALIAS pmtrack)

target_sources(pmtrack PRIVATE
    src/C_API/TrackerAPI.cpp)
target_link_libraries(pmtrack PRIVATE pmtrack_core)

# Public headers live in the shared include/ root (include/PMTrack).
target_include_directories(pmtrack PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)

pmsdk_apply_compiler_options(pmtrack)

target_compile_definitions(pmtrack PRIVATE PMTRACK_EXPORTS)
if(NOT BUILD_SHARED_LIBS)
    target_compile_definitions(pmtrack PUBLIC PMTRACK_STATIC)
endif()

set_target_properties(pmtrack PROPERTIES
    OUTPUT_NAME "PMTrackSDK"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    POSITION_INDEPENDENT_CODE ON
    DEBUG_POSTFIX "d")

# --- Verification (GoogleTest; stdlib-only module, calls the C API through the shared library) ---
if(PMSDK_BUILD_TESTS)
    find_package(GTest CONFIG REQUIRED)
    add_executable(pmtrack_tests
        tests/AllocCounter.cpp
        tests/ApiTests.cpp
        tests/CalibTests.cpp
        tests/CatalogTests.cpp
        tests/LayoutTests.cpp
        tests/LogTests.cpp
        tests/PerceptionTests.cpp
        tests/PipelineTests.cpp
        tests/SessionTests.cpp)
    target_link_libraries(pmtrack_tests PRIVATE pmtrack pmtrack_core nlohmann_json::nlohmann_json GTest::gtest_main)
    target_compile_definitions(pmtrack_tests PRIVATE PMTRACK_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
    pmsdk_apply_compiler_options(pmtrack_tests)
    include(GoogleTest)
    gtest_discover_tests(pmtrack_tests)

    # CLI validator: passes on the v1 catalogue, rejects each broken sample (exit code 1).
    add_test(NAME pmtrack_catalog_check_v1 COMMAND pmtrack_catalog_check ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/catalog_v1)
    foreach(bad IN ITEMS catalog_bad_missing_field catalog_bad_duplicate_glyph catalog_bad_schema)
        add_test(NAME pmtrack_catalog_check_${bad} COMMAND pmtrack_catalog_check ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/${bad})
        set_tests_properties(pmtrack_catalog_check_${bad} PROPERTIES WILL_FAIL TRUE)
    endforeach()
endif()

# --- Tools ---
add_executable(pmtrack_catalog_check tools/catalog_check.cpp)
target_link_libraries(pmtrack_catalog_check PRIVATE pmtrack_core)
pmsdk_apply_compiler_options(pmtrack_catalog_check)

# --- Install (independent package export) ---
include(GNUInstallDirs)
install(TARGETS pmtrack pmtrack_catalog_check
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY ${PROJECT_SOURCE_DIR}/include/PMTrack
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING PATTERN "*.h")
