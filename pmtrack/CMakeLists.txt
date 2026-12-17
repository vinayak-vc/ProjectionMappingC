# PMTrackSDK — tabletop perception module (OAK camera -> tracked objects) for PMArtGen.
# Independent product/DLL (docs/decisions.md D-060), modelled on holotrack/: its own target and
# output name, no link to pmsdk. The skeleton depends on the standard library only (no DepthAI,
# no OpenCV); those arrive with the device and perception cards.

add_library(pmtrack)
add_library(PMTrack::pmtrack ALIAS pmtrack)

target_sources(pmtrack PRIVATE
    src/C_API/TrackerAPI.cpp)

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
        tests/ApiTests.cpp
        tests/LayoutTests.cpp)
    target_link_libraries(pmtrack_tests PRIVATE pmtrack GTest::gtest_main)
    pmsdk_apply_compiler_options(pmtrack_tests)
    include(GoogleTest)
    gtest_discover_tests(pmtrack_tests)
endif()

# --- Install (independent package export) ---
include(GNUInstallDirs)
install(TARGETS pmtrack
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY ${PROJECT_SOURCE_DIR}/include/PMTrack
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
    FILES_MATCHING PATTERN "*.h")
