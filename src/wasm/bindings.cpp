// WASM/embind bindings — ADR-0001 §"API surface".
//
// Exposes a single JS-callable function:
//   analyzeSource(sourceText: string, platform: string, filename: string)
//     → JSON string conforming to docs/schema/struct-align.schema.json
//
// The TypeScript layer in extension/src/analyzer.ts wraps this function,
// parses the returned JSON, and validates against the bundled schema (in
// dev builds). The WASM module is compiled with MODULARIZE=1 and loaded
// asynchronously on first analysis request.

#include <emscripten/bind.h>

#include <string>

#include "core/config.hpp"
#include "core/reporter.hpp"
#include "core/types.hpp"
#include "parser/pipeline.hpp"

namespace
{

TargetPlatform parsePlatform(const std::string& s)
{
    if (s == "x86_64-windows") return TargetPlatform::X86_64_WINDOWS;
    if (s == "x86_32")         return TargetPlatform::X86_32;
    return TargetPlatform::X86_64_LINUX;
}

core::StdlibImpl parseStdlibImpl(const std::string& s)
{
    if (s == "libcxx")   return core::StdlibImpl::Libcxx;
    if (s == "msvc-stl") return core::StdlibImpl::MsvcStl;
    return core::StdlibImpl::Libstdcxx;
}

// Primary entry — returns a JSON string conforming to ADR-0003 output schema.
// Inputs:
//   source     — raw C++ source code as a string
//   platform   — "x86_64-linux" | "x86_64-windows" | "x86_32"
//   stdlib     — "libstdcxx" | "libcxx" | "msvc-stl"
//   filename   — used for diagnostic locations (purely informational in WASM)
//   threshold  — padding-percentage threshold; below this, no reorder suggested
std::string analyzeSource(std::string source,
                          std::string platform,
                          std::string stdlib,
                          std::string filename,
                          double      threshold)
{
    core::Config cfg;
    cfg.platform                          = parsePlatform(platform);
    cfg.stdlib_impl                       = parseStdlibImpl(stdlib);
    cfg.variant                           = core::Variant::Lightweight;
    cfg.output.format                     = core::OutputFormat::Json;
    cfg.output.padding_percentage_threshold =
        (threshold >= 0.0 && threshold <= 100.0) ? threshold : 5.0;

    const auto result = core::parser::analyzeSource(source, filename, cfg);
    return core::toJson(result);
}

} // namespace

EMSCRIPTEN_BINDINGS(struct_align_bindings)
{
    emscripten::function("analyzeSource", &analyzeSource);
}
