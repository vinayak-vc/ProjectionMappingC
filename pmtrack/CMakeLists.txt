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
find_package(OpenCV REQUIRED COMPONENTS core imgproc objdetect) # perception: morphology, components, minAreaRect (D-063); ArUco glyphs (D-066)
find_package(ZLIB REQUIRED) # session payloads (zlib is already pulled in by opencv4)

add_library(pmtrack_core STATIC
    src/Calib/RigProfile.cpp
    src/Calib/TableFrame.cpp
    src/Calib/ReadabilityMap.cpp
    src/Catalog/Catalog.cpp
    src/Catalog/MoldTemplate.cpp
    src/Core/Log.cpp
    src/Device/OakFrameSource.cpp
    src/Perception/ArmFilter.cpp
    src/Perception/BookFit.cpp
    src/Perception/GenericFit.cpp
    src/Perception/SilhouetteChannel.cpp
    src/Perception/CardChannel.cpp
    src/Perception/DepthChannel.cpp
    src/Perception/DepthPerception.cpp
    src/Perception/MoldFit.cpp
    src/Pipeline/Frame.cpp
    src/Pipeline/ReplayFrameSource.cpp
    src/Record/Session.cpp
    src/Record/SessionRecorder.cpp
    src/Tracking/TrackManager.cpp
    src/Pipeline/FrameRing.cpp
    src/Pipeline/SnapshotBuffer.cpp
    src/Pipeline/StatsCollector.cpp
    src/Pipeline/SyntheticFrameSource.cpp
    src/Pipeline/TrackerCore.cpp)
target_include_directories(pmtrack_core PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>)
target_link_libraries(pmtrack_core PUBLIC Threads::Threads ${CMAKE_DL_LIBS} PRIVATE nlohmann_json::nlohmann_json ZLIB::ZLIB opencv_core opencv_imgproc opencv_objdetect)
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
        tests/ApiFullTests.cpp
        tests/CalibTests.cpp
        tests/CatalogTests.cpp
        tests/LayoutTests.cpp
        tests/LogTests.cpp
        tests/PerceptionTests.cpp
        tests/PipelineTests.cpp
        tests/SessionTests.cpp
        tests/CardChannelTests.cpp
        tests/TrackingTests.cpp
        tests/HarnessTests.cpp
        tests/HealthTests.cpp
        tests/FaultTests.cpp
        tests/MoldFitTests.cpp
        tests/SilhouetteTests.cpp
         tests/SkinOutlineTests.cpp
        tests/MoldTemplateTests.cpp
        tests/OakFrameSourceTests.cpp
        tests/OscTests.cpp
        tests/ServiceTests.cpp
        tests/synthetic/IrRenderer.cpp
        tests/synthetic/Scenario.cpp)
    # The synthetic harness (tests/synthetic, M2-14) uses OpenCV directly (marker patterns, blur, noise).
    target_include_directories(pmtrack_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/synthetic)
    target_link_libraries(pmtrack_tests PRIVATE pmtrack pmtrack_core pmtrack_service_lib nlohmann_json::nlohmann_json GTest::gtest_main
        opencv_core opencv_imgproc opencv_objdetect)
    target_compile_definitions(pmtrack_tests PRIVATE PMTRACK_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/data"
        PMTRACK_SERVICE_EXE="$<TARGET_FILE:PMTrackService>")
    add_dependencies(pmtrack_tests PMTrackService)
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

# --- PMTrackService (M2-11): out-of-process tracker, OSC v1 over UDP ---
add_library(pmtrack_service_lib STATIC
    service/Osc.cpp
    service/Net.cpp
    service/Protocol.cpp
    service/ServiceConfig.cpp
    service/Service.cpp)
target_include_directories(pmtrack_service_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/service)
target_link_libraries(pmtrack_service_lib PUBLIC pmtrack_core)
if(WIN32)
    target_link_libraries(pmtrack_service_lib PUBLIC ws2_32)
endif()
pmsdk_apply_compiler_options(pmtrack_service_lib)

add_executable(PMTrackService service/main.cpp)
target_link_libraries(PMTrackService PRIVATE pmtrack_service_lib)
pmsdk_apply_compiler_options(PMTrackService)

add_executable(PMTrackOscDump service/osc_dump.cpp)
target_link_libraries(PMTrackOscDump PRIVATE pmtrack_service_lib)
pmsdk_apply_compiler_options(PMTrackOscDump)

# --- Tools ---
add_executable(pmtrack_catalog_check tools/catalog_check.cpp)
target_link_libraries(pmtrack_catalog_check PRIVATE pmtrack_core)
pmsdk_apply_compiler_options(pmtrack_catalog_check)

add_executable(pmtrack_template_gen tools/template_gen.cpp)
target_link_libraries(pmtrack_template_gen PRIVATE pmtrack_core)
pmsdk_apply_compiler_options(pmtrack_template_gen)

# Manual smoke/diagnostic tool: replays a session through the tracker (needs OpenCV imgcodecs for the
# PNG dumps). Not part of CI; see docs/architecture.md (PMTrack replay). Optional ctest when
# -DPMTRACK_REPLAY_SMOKE_DIR=<session> is given (e.g. the acc60 recording).
find_package(OpenCV REQUIRED COMPONENTS imgcodecs)
add_executable(pmtrack_replay tools/replay_tool.cpp)
target_link_libraries(pmtrack_replay PRIVATE pmtrack_core opencv_core opencv_imgcodecs)
pmsdk_apply_compiler_options(pmtrack_replay)
set(PMTRACK_REPLAY_SMOKE_DIR "" CACHE PATH "Session folder for the optional pmtrack_replay_smoke ctest")
if(PMSDK_BUILD_TESTS AND PMTRACK_REPLAY_SMOKE_DIR)
    add_test(NAME pmtrack_replay_smoke
        COMMAND pmtrack_replay ${PMTRACK_REPLAY_SMOKE_DIR} --max 300)
    set_tests_properties(pmtrack_replay_smoke PROPERTIES LABELS "manual" TIMEOUT 600)
endif()

# --- Install (independent package export) ---
include(GNUInstallDirs)
install(TARGETS pmtrack pmtrack_catalog_check PMTrackService
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY ${PROJECT_SOURCE_DIR}/include/PMTrack
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING PATTERN "*.h")

# --- PMTrackOak (M2-01): DepthAI plugin, optional (needs depthai-core v2.32, see oak/CMakeLists.txt) ---
option(PMTRACK_BUILD_OAK_PLUGIN "Build the PMTrackOak DepthAI plugin (requires depthai-core v2.x)" OFF)
if(PMTRACK_BUILD_OAK_PLUGIN)
    add_subdirectory(oak)
endif()
