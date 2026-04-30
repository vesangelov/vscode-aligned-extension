# Emscripten toolchain helper — pinned version per ADR-0001.
#
# The actual toolchain file ships with emsdk at:
#   ${EMSDK}/upstream/emscripten/cmake/Modules/Platform/Emscripten.cmake
#
# This file declares the version we depend on and verifies it at configure time
# when the host build is via emcmake. Bumping this is a separate PR with
# measured size/perf delta (per ADR-0001).

set(STRUCT_ALIGN_EMSCRIPTEN_VERSION "3.1.74"
    CACHE STRING "Required Emscripten toolchain version")

if(EMSCRIPTEN)
    if(DEFINED EMSCRIPTEN_VERSION AND NOT EMSCRIPTEN_VERSION VERSION_EQUAL STRUCT_ALIGN_EMSCRIPTEN_VERSION)
        message(WARNING
            "Emscripten ${EMSCRIPTEN_VERSION} differs from pinned "
            "${STRUCT_ALIGN_EMSCRIPTEN_VERSION}. WASM size/behavior may drift. "
            "See ADR-0001.")
    endif()
endif()
