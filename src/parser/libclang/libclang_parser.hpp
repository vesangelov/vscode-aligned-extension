#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "core/analysis_result.hpp"
#include "core/config.hpp"

// Variant B parser — full C++ frontend via libclang (ADR-0004).
//
// Unlike Variant A (regex-based, in-WASM), Variant B:
//   * resolves user-defined types accurately (no UNKNOWN_TYPE for `MyStruct`),
//   * gets exact stdlib sizes via `clang_Type_getSizeOf` (no STDLIB_HEURISTIC),
//   * understands inheritance, templates (instantiated), bitfields properly,
//   * costs ~50 MB of libclang at runtime and 100ms–2s per parse,
//   * is only invoked when the user opts in (variant = "libclang").

namespace core::parser::libclang
{

struct ParseFileOptions
{
    // Extra `-I`, `-D` etc. flags to pass to libclang. Empty by default;
    // populated from compile_commands.json (Phase 4.2) or user config.
    std::vector<std::string> extra_args;

    // Timeout for the parse step. Default 5s per ADR-0004.
    std::size_t timeout_seconds = 5;
};

// Parse the file with libclang and produce an AnalysisResult conforming to
// ADR-0003. The result's `generator.variant` will be `"libclang"`.
//
// Errors-as-data: never throws; libclang diagnostics → result.warnings/errors.
core::AnalysisResult parseFile(const std::filesystem::path& path,
                               const core::Config&          config,
                               const ParseFileOptions&      options = {});

// libclang version this binary was compiled against. Useful for `--version`
// and for diagnostics ("requires libclang ≥ 14").
std::string libclangVersion();

} // namespace core::parser::libclang
