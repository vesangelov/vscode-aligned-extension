# WASM module — Variant A in the VSCode extension. Spec: ADR-0001.
#
# Built only when configured with the Emscripten toolchain:
#   emcmake cmake -S . -B build-wasm -DBUILD_WASM=ON -DBUILD_CLI=OFF -DBUILD_TESTS=OFF
#
# Produces:
#   <build>/struct_align.js   — ES module glue + WASM loader
#   <build>/struct_align.wasm — compiled binary
#
# The TypeScript extension imports the .js glue and calls the embind
# function `analyzeSource(source, platform, stdlib, filename, threshold)`.

if(NOT EMSCRIPTEN)
    message(FATAL_ERROR
        "src/wasm/ requires the Emscripten toolchain. Use emcmake:\n"
        "  emcmake cmake -S . -B build-wasm -DBUILD_WASM=ON -DBUILD_CLI=OFF -DBUILD_TESTS=OFF")
endif()

add_executable(struct_align_wasm bindings.cpp)

target_link_libraries(struct_align_wasm PRIVATE struct-align-core)
target_compile_features(struct_align_wasm PRIVATE cxx_std_20)

# Compile + link flags — ADR-0001 §"WASM module configuration".
target_compile_options(struct_align_wasm PRIVATE
    "-Oz"               # size optimization
    "-fexceptions"      # ADR-0001: keep exceptions (size cost ~10–15 KB)
)

target_link_options(struct_align_wasm PRIVATE
    "-Oz"
    "-fexceptions"
    "--bind"                                  # link embind
    "-sMODULARIZE=1"                           # async module factory
    "-sEXPORT_ES6=1"                           # ES module
    "-sENVIRONMENT=web,node"                   # works in VSCode (web) + Node tests
    "-sALLOW_MEMORY_GROWTH=1"                  # grow heap on demand
    "-sEXPORT_NAME=createStructAlignModule"    # factory function name
)

# Emit struct_align.{js,wasm} into the build root.
set_target_properties(struct_align_wasm PROPERTIES
    OUTPUT_NAME "struct_align"
    SUFFIX      ".js")

# Install WASM artefacts next to extension/wasm/ for packaging.
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/struct_align.js
    ${CMAKE_CURRENT_BINARY_DIR}/struct_align.wasm
    DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/struct-align/wasm)
