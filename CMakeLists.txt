cmake_minimum_required(VERSION 3.20)

project(vscode-alignment-extension VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(vscode-alignment-extension main.cpp)

target_include_directories(vscode-alignment-extension PRIVATE src)

# ─── Tests ────────────────────────────────────────────────────────────────────

include(FetchContent)
FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG        v1.14.0
)
# Prevent GTest from overriding our compiler/linker settings on Windows
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

enable_testing()

add_executable(layout_tests test/test_layout.cpp)
target_include_directories(layout_tests PRIVATE ${CMAKE_SOURCE_DIR} src)
target_link_libraries(layout_tests PRIVATE GTest::gtest_main)

include(GoogleTest)
gtest_discover_tests(layout_tests)