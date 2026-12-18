# Project-wide compiler contract: C++20, strict warnings, no vendor extensions.
# Apply to every PMSDK target (library, tests, examples) for identical diagnostics.
function(pmsdk_apply_compiler_options target)
    target_compile_features(${target} PUBLIC cxx_std_20)
    set_target_properties(${target} PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF)

    if(MSVC)
        target_compile_options(${target} PRIVATE
            /W4
            /permissive-
            /utf-8
            /Zc:__cplusplus
            /Zc:preprocessor
            /EHsc
            /arch:AVX2)
        if(PMSDK_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE /WX)
        endif()
    else()
        target_compile_options(${target} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wshadow
            -Wconversion
            -Wsign-conversion)
        # AVX2 is an x86-64 tuning flag only (no intrinsics are used). clang rejects it on arm64, e.g. the
        # Apple Silicon macos-latest CI runners, so it is limited to x86 hosts.
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64|i[3-6]86)$")
            target_compile_options(${target} PRIVATE -mavx2)
        endif()
        if(PMSDK_WARNINGS_AS_ERRORS)
            target_compile_options(${target} PRIVATE -Werror)
        endif()
    endif()
endfunction()
