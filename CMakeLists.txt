cmake_minimum_required(VERSION 3.20)
project(struct-align VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ─── Options ──────────────────────────────────────────────────────────────────
option(BUILD_TESTS              "Build test suite"                   ON)
option(BUILD_CLI                "Build CLI binary"                   ON)
option(BUILD_WASM               "Build WASM module (Emscripten)"     OFF)
option(BUILD_LIBCLANG_PARSER    "Build Variant B (libclang)"         OFF)
option(STRUCT_ALIGN_DEV         "Enable dev-only checks/asserts"     OFF)

set(STRUCT_ALIGN_TIDY_PROFILE "aggressive"
    CACHE STRING "clang-tidy profile: aggressive | balanced")
set_property(CACHE STRUCT_ALIGN_TIDY_PROFILE
    PROPERTY STRINGS "aggressive" "balanced")

# ─── Tooling configuration ────────────────────────────────────────────────────
# Sync the active .clang-tidy with the chosen profile (ADR-0011).
configure_file(
    "${CMAKE_SOURCE_DIR}/cmake/tidy/${STRUCT_ALIGN_TIDY_PROFILE}.tidy"
    "${CMAKE_SOURCE_DIR}/.clang-tidy" COPYONLY)

# Always emit compile_commands.json — needed by libclang parser and IDE tooling.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Emscripten version sync (no-op if not building with emcmake).
include("${CMAKE_SOURCE_DIR}/cmake/toolchain/Emscripten.cmake")

# ─── Core (header-only INTERFACE library) ─────────────────────────────────────
add_library(struct-align-core INTERFACE)
target_include_directories(struct-align-core INTERFACE
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/struct-align>)
target_compile_features(struct-align-core INTERFACE cxx_std_20)

# ─── CLI ──────────────────────────────────────────────────────────────────────
# Phase 1 migration moves the entry point to src/cli/main.cpp; until then we
# build from the legacy root-level main.cpp so the build stays green.
if(BUILD_CLI AND NOT EMSCRIPTEN)
    if(EXISTS "${CMAKE_SOURCE_DIR}/src/cli/main.cpp")
        add_executable(struct-align-cli src/cli/main.cpp)
    elseif(EXISTS "${CMAKE_SOURCE_DIR}/main.cpp")
        add_executable(struct-align-cli main.cpp)
    endif()

    if(TARGET struct-align-cli)
        target_link_libraries(struct-align-cli PRIVATE struct-align-core)
    endif()
endif()

# ─── Variant B (libclang) — gated, off by default (Phase 4) ───────────────────
if(BUILD_LIBCLANG_PARSER)
    if(EXISTS "${CMAKE_SOURCE_DIR}/src/parser/libclang/CMakeLists.txt")
        add_subdirectory(src/parser/libclang)
    else()
        message(FATAL_ERROR
            "BUILD_LIBCLANG_PARSER=ON but src/parser/libclang/CMakeLists.txt "
            "is missing. Variant B is a Phase 4 deliverable; see ADR-0004.")
    endif()
endif()

# ─── WASM bindings — gated, requires Emscripten (Phase 3) ─────────────────────
if(BUILD_WASM AND EMSCRIPTEN)
    if(EXISTS "${CMAKE_SOURCE_DIR}/src/wasm/CMakeLists.txt")
        add_subdirectory(src/wasm)
    else()
        message(FATAL_ERROR
            "BUILD_WASM=ON but src/wasm/CMakeLists.txt is missing. "
            "WASM module is a Phase 3 deliverable; see ADR-0001.")
    endif()
endif()

# ─── Tests ────────────────────────────────────────────────────────────────────
if(BUILD_TESTS)
    enable_testing()

    include(FetchContent)
    FetchContent_Declare(
        googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG        v1.14.0
    )
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)

    # Phase 1 migration moves the test to test/core/test_layout.cpp.
    if(EXISTS "${CMAKE_SOURCE_DIR}/test/core/test_layout.cpp")
        add_executable(layout_tests test/core/test_layout.cpp)
    elseif(EXISTS "${CMAKE_SOURCE_DIR}/test/test_layout.cpp")
        add_executable(layout_tests test/test_layout.cpp)
    endif()

    if(TARGET layout_tests)
        target_link_libraries(layout_tests
            PRIVATE struct-align-core GTest::gtest_main)

        include(GoogleTest)
        gtest_discover_tests(layout_tests)
    endif()
endif()

# ─── Install & package config ─────────────────────────────────────────────────
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# Header install — works for both flat (pre-Phase-1) and modular (post-Phase-1)
# layouts. Modular layout will end up at <prefix>/include/struct-align/{core,parser}/...
install(DIRECTORY src/
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/struct-align
        FILES_MATCHING PATTERN "*.hpp")

install(TARGETS struct-align-core
        EXPORT struct-align-targets
        INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

if(BUILD_CLI AND NOT EMSCRIPTEN AND TARGET struct-align-cli)
    install(TARGETS struct-align-cli
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

# Schema files are authored in Phase 2; install only when present.
foreach(_schema struct-align.schema.json struct-align.config.schema.json)
    if(EXISTS "${CMAKE_SOURCE_DIR}/docs/schema/${_schema}")
        install(FILES "docs/schema/${_schema}"
                DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/struct-align/schema)
    endif()
endforeach()

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/struct-align-config-version.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)

configure_package_config_file(
    cmake/struct-align-config.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/struct-align-config.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/struct-align)

install(EXPORT struct-align-targets
        FILE struct-align-targets.cmake
        NAMESPACE struct-align::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/struct-align)

install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/struct-align-config.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/struct-align-config-version.cmake"
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/struct-align)
