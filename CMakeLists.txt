cmake_minimum_required(VERSION 3.20)
project(struct-align VERSION 1.2.0 LANGUAGES CXX)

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

# ─── CLI subsystem ────────────────────────────────────────────────────────────
# Native-only (filesystem + getenv). Header-only core does NOT depend on this.
# WASM target skips the whole subsystem.
if(BUILD_CLI AND NOT EMSCRIPTEN)
    # JSON dependency for config loading (ADR-0008).
    include(FetchContent)
    FetchContent_Declare(
        nlohmann_json
        GIT_REPOSITORY https://github.com/nlohmann/json.git
        GIT_TAG        v3.11.3
    )
    set(JSON_BuildTests OFF CACHE INTERNAL "")
    FetchContent_MakeAvailable(nlohmann_json)

    # Static library hosting CLI building blocks (config loader, etc.). The
    # eventual `struct-align-cli` executable links this; tests link it too.
    if(EXISTS "${CMAKE_SOURCE_DIR}/src/cli/config_loader.cpp")
        set(STRUCT_ALIGN_CLI_LIB_SOURCES src/cli/config_loader.cpp)
        if(EXISTS "${CMAKE_SOURCE_DIR}/src/cli/parse_cache.cpp")
            list(APPEND STRUCT_ALIGN_CLI_LIB_SOURCES src/cli/parse_cache.cpp)
        endif()
        add_library(struct-align-cli-lib STATIC ${STRUCT_ALIGN_CLI_LIB_SOURCES})
        target_include_directories(struct-align-cli-lib PUBLIC src)
        target_link_libraries(struct-align-cli-lib
            PUBLIC  struct-align-core
            PRIVATE nlohmann_json::nlohmann_json)
    endif()

    # CLI executable — only when src/cli/main.cpp exists (Phase 2 deliverable).
    if(EXISTS "${CMAKE_SOURCE_DIR}/src/cli/main.cpp")
        add_executable(struct-align-cli src/cli/main.cpp)
        if(TARGET struct-align-cli-lib)
            target_link_libraries(struct-align-cli PRIVATE struct-align-cli-lib)
        else()
            target_link_libraries(struct-align-cli PRIVATE struct-align-core)
        endif()
    endif()
endif()

# Wire libclang Variant B into the CLI when its parser library is built.
# This block runs AFTER the libclang subdirectory has had a chance to define
# struct-align-libclang (see below).

# ─── Variant B (libclang) — gated, off by default (Phase 4) ───────────────────
if(BUILD_LIBCLANG_PARSER)
    if(EXISTS "${CMAKE_SOURCE_DIR}/src/parser/libclang/CMakeLists.txt")
        add_subdirectory(src/parser/libclang)
    else()
        message(FATAL_ERROR
            "BUILD_LIBCLANG_PARSER=ON but src/parser/libclang/CMakeLists.txt "
            "is missing. Variant B is a Phase 4 deliverable; see ADR-0004.")
    endif()

    # Wire the libclang parser into the CLI binary when both are present.
    if(TARGET struct-align-cli AND TARGET struct-align-libclang)
        target_link_libraries(struct-align-cli PRIVATE struct-align-libclang)
        target_compile_definitions(struct-align-cli PRIVATE STRUCT_ALIGN_HAS_LIBCLANG=1)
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

    # CLI subsystem tests (config loader, etc.). Skipped when CLI is disabled
    # (e.g., WASM builds) or when the loader source has not yet been authored.
    if(TARGET struct-align-cli-lib
       AND EXISTS "${CMAKE_SOURCE_DIR}/test/cli/test_config_loader.cpp")
        add_executable(config_loader_tests test/cli/test_config_loader.cpp)
        target_link_libraries(config_loader_tests
            PRIVATE struct-align-cli-lib GTest::gtest_main)
        include(GoogleTest)
        gtest_discover_tests(config_loader_tests)
    endif()

    if(TARGET struct-align-cli-lib
       AND EXISTS "${CMAKE_SOURCE_DIR}/test/cli/test_parse_cache.cpp")
        add_executable(parse_cache_tests test/cli/test_parse_cache.cpp)
        target_link_libraries(parse_cache_tests
            PRIVATE struct-align-cli-lib GTest::gtest_main)
        include(GoogleTest)
        gtest_discover_tests(parse_cache_tests)
    endif()

    # Parser tests (Stage 1, 2, 3, 4 as they ship). Header-only — link only
    # against struct-align-core.
    if(EXISTS "${CMAKE_SOURCE_DIR}/test/parser/test_lex_stage.cpp")
        add_executable(lex_stage_tests test/parser/test_lex_stage.cpp)
        target_link_libraries(lex_stage_tests
            PRIVATE struct-align-core GTest::gtest_main)
        include(GoogleTest)
        gtest_discover_tests(lex_stage_tests)
    endif()
    if(EXISTS "${CMAKE_SOURCE_DIR}/test/parser/test_scope_stage.cpp")
        add_executable(scope_stage_tests test/parser/test_scope_stage.cpp)
        target_link_libraries(scope_stage_tests
            PRIVATE struct-align-core GTest::gtest_main)
        include(GoogleTest)
        gtest_discover_tests(scope_stage_tests)
    endif()
    if(EXISTS "${CMAKE_SOURCE_DIR}/test/parser/test_field_stage.cpp")
        add_executable(field_stage_tests test/parser/test_field_stage.cpp)
        target_link_libraries(field_stage_tests
            PRIVATE struct-align-core GTest::gtest_main)
        include(GoogleTest)
        gtest_discover_tests(field_stage_tests)
    endif()
    if(EXISTS "${CMAKE_SOURCE_DIR}/test/parser/test_resolve_stage.cpp")
        add_executable(resolve_stage_tests test/parser/test_resolve_stage.cpp)
        target_link_libraries(resolve_stage_tests
            PRIVATE struct-align-core GTest::gtest_main)
        include(GoogleTest)
        gtest_discover_tests(resolve_stage_tests)
    endif()

    # End-to-end fixture runner — depends on nlohmann/json (only available
    # when BUILD_CLI is ON, since it's pulled by the CLI subsystem).
    if(EXISTS "${CMAKE_SOURCE_DIR}/test/parser/test_parser_fixtures.cpp"
       AND TARGET nlohmann_json::nlohmann_json)
        add_executable(parser_fixture_tests test/parser/test_parser_fixtures.cpp)
        target_link_libraries(parser_fixture_tests
            PRIVATE struct-align-core GTest::gtest_main
                    nlohmann_json::nlohmann_json)
        target_compile_definitions(parser_fixture_tests PRIVATE
            STRUCT_ALIGN_FIXTURES_DIR="${CMAKE_SOURCE_DIR}/test/fixtures/parser")
        include(GoogleTest)
        gtest_discover_tests(parser_fixture_tests)
    endif()

    # Differential test against the host compiler's own sizeof/alignof.
    if(EXISTS "${CMAKE_SOURCE_DIR}/test/parser/test_abi_layout.cpp")
        add_executable(abi_layout_tests test/parser/test_abi_layout.cpp)
        target_link_libraries(abi_layout_tests
            PRIVATE struct-align-core GTest::gtest_main)
        target_compile_definitions(abi_layout_tests PRIVATE
            STRUCT_ALIGN_ABI_CORPUS="${CMAKE_SOURCE_DIR}/test/fixtures/abi/structs.hpp")
        include(GoogleTest)
        gtest_discover_tests(abi_layout_tests)
    endif()

    # Benchmark suite — ADR-0010 performance budgets. Always built in release
    # mode for representative timings; assertions use generous bounds suited
    # to shared-VM CI runners (see test/bench/test_parser_bench.cpp).
    if(EXISTS "${CMAKE_SOURCE_DIR}/test/bench/test_parser_bench.cpp")
        add_executable(parser_bench test/bench/test_parser_bench.cpp)
        target_link_libraries(parser_bench
            PRIVATE struct-align-core GTest::gtest_main)
        # Force optimization for benchmarks even in Debug builds — without -O2
        # the numbers are misleading.
        target_compile_options(parser_bench PRIVATE
            $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-O2>
            $<$<CXX_COMPILER_ID:MSVC>:/O2>)
        include(GoogleTest)
        gtest_discover_tests(parser_bench)
    endif()

    # libclang Variant B tests — only when the parser library is built.
    if(TARGET struct-align-libclang
       AND EXISTS "${CMAKE_SOURCE_DIR}/test/parser/libclang/test_libclang_parser.cpp")
        add_executable(libclang_parser_tests
            test/parser/libclang/test_libclang_parser.cpp)
        target_link_libraries(libclang_parser_tests
            PRIVATE struct-align-libclang GTest::gtest_main)
        include(GoogleTest)
        gtest_discover_tests(libclang_parser_tests)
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
