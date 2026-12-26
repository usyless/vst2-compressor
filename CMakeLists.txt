cmake_minimum_required(VERSION 3.31...4.4.2)

set(CMAKE_EXPORT_NO_PACKAGE_REGISTRY ON CACHE BOOL "" FORCE)
set(CMAKE_FIND_USE_PACKAGE_REGISTRY OFF CACHE BOOL "" FORCE)

project(
    vst2-compressor
    VERSION 0.1.0
    LANGUAGES C CXX RC
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Choose the type of build." FORCE)
endif()

include(CMakeDependentOption)
include(FetchContent)

##### Options
option(VST2COMP_USE_INTERPROCEDURAL_OPTIMIZATION "Enable LTO/ThinLTO/LTCG" ON)
option(VST2COMP_NATIVE_ARCH "Optimize for the current host CPU architecture" ON)
option(VST2COMP_WARNINGS_AS_ERRORS "Treat compiler warnings as errors on project targets" ON)
option(VST2COMP_BUILD_TESTS "Build unit and integration tests" ON)
cmake_dependent_option(VST2COMP_USE_STATIC_MSVCRT
    "Use the static release/debug MSVCRT (/MT) so the VST2 DLL has zero external runtime dependencies" ON
    "MSVC" OFF
)

macro(set_tracked_cache_version VAR_NAME DEFAULT_VAL DOCSTRING)
    if(NOT "${${VAR_NAME}_LAST_DEFAULT}" STREQUAL "${DEFAULT_VAL}")
        set(${VAR_NAME} "${DEFAULT_VAL}" CACHE STRING "${DOCSTRING}" FORCE)
        set(${VAR_NAME}_LAST_DEFAULT "${DEFAULT_VAL}" CACHE INTERNAL "Tracks default change for ${VAR_NAME}")
    else()
        set(${VAR_NAME} "${DEFAULT_VAL}" CACHE STRING "${DOCSTRING}")
    endif()
endmacro()

set_tracked_cache_version(VST2COMP_USYLIBPP_VERSION "main" "usylibpp git tag/branch")

if(WIN32)
    message(STATUS "[${PROJECT_NAME}] Static MSVCRT (/MT): ${VST2COMP_USE_STATIC_MSVCRT}")
endif()
message(STATUS "[${PROJECT_NAME}] Interprocedural optimization: ${VST2COMP_USE_INTERPROCEDURAL_OPTIMIZATION}")
message(STATUS "[${PROJECT_NAME}] Native CPU arch optimization: ${VST2COMP_NATIVE_ARCH}")

if(VST2COMP_USE_STATIC_MSVCRT)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
if(VST2COMP_USE_INTERPROCEDURAL_OPTIMIZATION)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
endif()

set(VST2COMP_BIN_DIR "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${VST2COMP_BIN_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE "${VST2COMP_BIN_DIR}")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG "${VST2COMP_BIN_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${VST2COMP_BIN_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_RELEASE "${VST2COMP_BIN_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_DEBUG "${VST2COMP_BIN_DIR}")

##### FetchContent dependencies (usylibpp with Windows + WIL + Glaze only; headless DLL)
set(USYLIBPP_ENABLE_WINDOWS ON CACHE BOOL "" FORCE)
set(USYLIBPP_ENABLE_WINDOWS_UNICODE ON CACHE BOOL "" FORCE)
set(USYLIBPP_ENABLE_WIL ON CACHE BOOL "" FORCE)
set(USYLIBPP_ENABLE_GLAZE ON CACHE BOOL "" FORCE)
set(USYLIBPP_ENABLE_TASK_DIALOG_DARK_MODE OFF CACHE BOOL "" FORCE)
set(USYLIBPP_ENABLE_WINDOWS_IMAGING OFF CACHE BOOL "" FORCE)
set(USYLIBPP_ENABLE_WINDOWS_HID OFF CACHE BOOL "" FORCE)
set(USYLIBPP_ENABLE_HTTP OFF CACHE BOOL "" FORCE)
set(USYLIBPP_ENABLE_UPDATER OFF CACHE BOOL "" FORCE)
set(USYLIBPP_ENABLE_UI OFF CACHE BOOL "" FORCE)
set(USYLIBPP_ENABLE_WINTOAST OFF CACHE BOOL "" FORCE)
set(USYLIBPP_ENABLE_VOIDTOOLS_EVERYTHING OFF CACHE BOOL "" FORCE)
set(USYLIBPP_ENABLE_VOIDTOOLS_EVERYTHING3 OFF CACHE BOOL "" FORCE)
set(USYLIBPP_ENABLE_EVERYTHING_EXE OFF CACHE BOOL "" FORCE)
set(USYLIBPP_ENABLE_SQLITE OFF CACHE BOOL "" FORCE)
set(USYLIBPP_ENABLE_MIMALLOC OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    usylibpp
    GIT_REPOSITORY https://github.com/usyless/usylibpp.git
    GIT_TAG "${VST2COMP_USYLIBPP_VERSION}"
    GIT_SHALLOW TRUE
    EXCLUDE_FROM_ALL
    SYSTEM
)
FetchContent_MakeAvailable(usylibpp)

##### Version header
foreach(_part IN ITEMS MAJOR MINOR PATCH TWEAK)
    if(DEFINED PROJECT_VERSION_${_part} AND NOT "${PROJECT_VERSION_${_part}}" STREQUAL "")
        set(VST2COMP_VERSION_${_part} "${PROJECT_VERSION_${_part}}")
    else()
        set(VST2COMP_VERSION_${_part} 0)
    endif()
endforeach()
set(VST2COMP_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
configure_file("${PROJECT_SOURCE_DIR}/resources/version.h.in" "${VST2COMP_GENERATED_DIR}/vst2comp_version.h" @ONLY)

##### Common interface target
add_library(vst2comp_common INTERFACE)
target_include_directories(vst2comp_common INTERFACE
    "${PROJECT_SOURCE_DIR}/include"
    "${PROJECT_SOURCE_DIR}/resources"
    "${VST2COMP_GENERATED_DIR}"
)
target_link_libraries(vst2comp_common INTERFACE usylibpp::usylibpp)
target_compile_definitions(vst2comp_common INTERFACE
    WINVER=0x0A00
    _WIN32_WINNT=0x0A00
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
    _CRT_SECURE_NO_WARNINGS
    $<$<CONFIG:Release>:NDEBUG>
)

if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND MSVC)
    # clang-cl: MSVC ABI with full LLVM Zen/native microarchitecture optimizations
    target_compile_options(vst2comp_common INTERFACE
        /EHsc
        /W4
        /permissive-
        /Zc:__cplusplus
        /utf-8
        -Wextra
        -Wshadow
        -Wconversion
        -Wdouble-promotion
        -Wno-unknown-pragmas
        $<$<BOOL:${VST2COMP_WARNINGS_AS_ERRORS}>:/WX>
        $<$<CONFIG:Debug>:/Zi /Od>
        $<$<CONFIG:Release>:
            /O2
            /Ob2
            /Oi
            /Gy
            /Gw
            /clang:-O3
            /clang:-fno-math-errno
            /clang:-fno-trapping-math
        >
    )
    if(VST2COMP_NATIVE_ARCH)
        target_compile_options(vst2comp_common INTERFACE
            $<$<CONFIG:Release>:/clang:-march=native /clang:-mtune=native>
        )
    endif()
    target_link_options(vst2comp_common INTERFACE
        $<$<CONFIG:Debug>:/DEBUG>
        $<$<CONFIG:Release>:/OPT:REF /OPT:ICF>
    )
elseif(MSVC)
    target_compile_options(vst2comp_common INTERFACE
        /EHsc
        /W4
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
        $<$<BOOL:${VST2COMP_WARNINGS_AS_ERRORS}>:/WX>
        $<$<CONFIG:Debug>:/Zi /Od>
        $<$<CONFIG:Release>:/O2 /Ob2 /Oi /Ot /Gy /Gw /favor:AMD64>
    )
    if(VST2COMP_NATIVE_ARCH)
        target_compile_options(vst2comp_common INTERFACE
            $<$<CONFIG:Release>:/arch:AVX512>
        )
    endif()
    target_link_options(vst2comp_common INTERFACE
        $<$<CONFIG:Debug>:/DEBUG>
        $<$<CONFIG:Release>:/OPT:REF /OPT:ICF>
    )
endif()

##### vst2-compressor.dll (VST2 64-bit audio compressor plugin with lightweight Win32 editor)
add_library(vst2-compressor SHARED
    src/vst2_plugin.cpp
    src/editor.cpp
    src/vst2_compressor.def
    resources/vst2_compressor.rc
)
set_target_properties(vst2-compressor PROPERTIES
    CXX_SCAN_FOR_MODULES OFF
    PREFIX ""
    OUTPUT_NAME "vst2-compressor"
)
target_link_libraries(vst2-compressor PRIVATE vst2comp_common kernel32 user32 gdi32 comctl32)

# Copy the default sidecar config next to vst2-compressor.dll in build/bin/
add_custom_command(TARGET vst2-compressor POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${PROJECT_SOURCE_DIR}/config/vst2-compressor.json"
        "$<TARGET_FILE_DIR:vst2-compressor>/vst2-compressor.json"
    VERBATIM
)

##### Unit & integration tests
if(VST2COMP_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

##### clang-tidy static analysis target
find_program(CLANG_TIDY_EXECUTABLE clang-tidy)
if(CLANG_TIDY_EXECUTABLE)
    file(GLOB _tidy_tests CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/tests/*_test.cpp")
    add_custom_target(clang-tidy
        COMMAND "${CLANG_TIDY_EXECUTABLE}" -p "${CMAKE_BINARY_DIR}"
            "${PROJECT_SOURCE_DIR}/src/vst2_plugin.cpp"
            "${PROJECT_SOURCE_DIR}/src/editor.cpp"
            ${_tidy_tests}
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        COMMENT "Running clang-tidy across all project sources..."
        USES_TERMINAL
        VERBATIM
    )
endif()
