# FindLibClang.cmake — locates libclang on Linux / macOS / Windows per ADR-0004.
#
# Strategy:
#   1. If LIBCLANG_PATH is set (env var or CMake var), use it directly.
#   2. Try CMake's standard `find_package(Clang CONFIG)` (works for Homebrew,
#      manual LLVM installs, distros that ship LLVMConfig.cmake).
#   3. Fall back to explicit per-OS search paths from ADR-0004.
#
# Sets:
#   LIBCLANG_FOUND          — TRUE/FALSE
#   LIBCLANG_LIBRARY        — full path to libclang.so / .dylib / .dll
#   LIBCLANG_INCLUDE_DIR    — directory containing clang-c/Index.h
#   LIBCLANG_VERSION_STRING — version (best-effort)

include_guard(GLOBAL)

# ─── Explicit override via env or cache ───────────────────────────────────────
if(DEFINED ENV{LIBCLANG_PATH} AND NOT LIBCLANG_PATH)
    set(LIBCLANG_PATH "$ENV{LIBCLANG_PATH}" CACHE STRING "")
endif()

if(LIBCLANG_PATH AND EXISTS "${LIBCLANG_PATH}")
    set(LIBCLANG_LIBRARY "${LIBCLANG_PATH}" CACHE FILEPATH "" FORCE)
endif()

# ─── Per-OS hint paths from ADR-0004 ──────────────────────────────────────────
set(_libclang_lib_hints "")
set(_libclang_inc_hints "")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    foreach(_v 22 21 20 19 18 17 16 15 14)
        list(APPEND _libclang_lib_hints
            "/usr/lib/llvm-${_v}/lib"
            "/usr/lib/x86_64-linux-gnu")
        list(APPEND _libclang_inc_hints
            "/usr/lib/llvm-${_v}/include"
            "/usr/include")
    endforeach()
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    list(APPEND _libclang_lib_hints
        "/Library/Developer/CommandLineTools/usr/lib"
        "/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/lib"
        "/opt/homebrew/opt/llvm/lib"
        "/usr/local/opt/llvm/lib")
    list(APPEND _libclang_inc_hints
        "/Library/Developer/CommandLineTools/usr/include"
        "/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/include"
        "/opt/homebrew/opt/llvm/include"
        "/usr/local/opt/llvm/include")
elseif(WIN32)
    list(APPEND _libclang_lib_hints
        "C:/Program Files/LLVM/lib"
        "C:/Program Files/LLVM/bin"
        "$ENV{ProgramFiles}/LLVM/lib"
        "$ENV{ProgramFiles}/LLVM/bin")
    list(APPEND _libclang_inc_hints
        "C:/Program Files/LLVM/include"
        "$ENV{ProgramFiles}/LLVM/include")
endif()

# ─── Find the library ─────────────────────────────────────────────────────────
if(NOT LIBCLANG_LIBRARY)
    find_library(LIBCLANG_LIBRARY
        NAMES clang libclang clang.dll
        HINTS ${_libclang_lib_hints}
        DOC "Path to libclang shared library")
endif()

# ─── Find the header ──────────────────────────────────────────────────────────
find_path(LIBCLANG_INCLUDE_DIR
    NAMES clang-c/Index.h
    HINTS ${_libclang_inc_hints}
    DOC "Directory containing clang-c/Index.h")

# ─── Version probing (best-effort) ────────────────────────────────────────────
if(LIBCLANG_LIBRARY)
    get_filename_component(_libclang_basename "${LIBCLANG_LIBRARY}" NAME)
    if(_libclang_basename MATCHES "libclang-([0-9]+)")
        set(LIBCLANG_VERSION_STRING "${CMAKE_MATCH_1}")
    endif()
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(LibClang
    REQUIRED_VARS LIBCLANG_LIBRARY LIBCLANG_INCLUDE_DIR
    VERSION_VAR   LIBCLANG_VERSION_STRING)

mark_as_advanced(LIBCLANG_LIBRARY LIBCLANG_INCLUDE_DIR)
