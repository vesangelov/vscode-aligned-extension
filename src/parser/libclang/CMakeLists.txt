# Variant B (libclang) — ADR-0004.
#
# Compiled into `struct-align-libclang` static library; linked into the CLI
# when BUILD_LIBCLANG_PARSER=ON. Never linked into core/ (header-only) or
# WASM module (libclang doesn't compile to WASM at usable size).

list(PREPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")
find_package(LibClang REQUIRED)

add_library(struct-align-libclang STATIC
    libclang_parser.cpp)

target_include_directories(struct-align-libclang
    PUBLIC  "${CMAKE_SOURCE_DIR}/src"
    PRIVATE "${LIBCLANG_INCLUDE_DIR}")

target_link_libraries(struct-align-libclang
    PUBLIC  struct-align-core
    PRIVATE "${LIBCLANG_LIBRARY}")

target_compile_features(struct-align-libclang PUBLIC cxx_std_20)

message(STATUS "struct-align: libclang at ${LIBCLANG_LIBRARY}")
message(STATUS "struct-align: libclang headers at ${LIBCLANG_INCLUDE_DIR}")
if(LIBCLANG_VERSION_STRING)
    message(STATUS "struct-align: libclang version ${LIBCLANG_VERSION_STRING}")
endif()
