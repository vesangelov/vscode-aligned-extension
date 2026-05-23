#pragma once

#include "core/analysis_result.hpp"
#include "core/config.hpp"
#include "core/types.hpp"

#include <map>
#include <optional>
#include <string>

// CLI-side configuration loader — ADR-0008 5-level cascade.
//
// This subsystem is native-only (filesystem + getenv); it is NOT part of the
// header-only core library and is NOT compiled into the WASM module. The
// VSCode extension constructs a `core::Config` directly via embind and hands
// it to the analysis pipeline.

namespace cli
{

// Host info — detected from the running OS or injected for tests so platform
// detection does not leak into test outcomes.
struct HostInfo
{
    TargetPlatform platform;
    core::StdlibImpl stdlib;
};

// Detect host platform / stdlib from compile-time macros.
//   Linux   → x86_64-linux + libstdcxx
//   macOS   → x86_64-linux ABI + libcxx
//   Windows → x86_64-windows + msvc-stl
HostInfo detectHost();

// CLI-level inputs. Constructed by `parseCliArgs` or by tests directly.
struct ConfigSources
{
    // Per-key overrides from CLI flags. Keys are dotted paths matching the
    // Config schema (e.g., "platform", "libclang.path", "output.format").
    std::map<std::string, std::string> cli_overrides;

    // Custom type registrations from --type flags. Object-merged into
    // config.types at layer 1.
    std::map<std::string, core::ConfigTypeEntry> cli_types;

    // Path passed via --config <path>. If set, overrides walk-up discovery
    // for layer 3.
    std::optional<std::string> explicit_config_path;

    // True if --no-config was supplied — skip layers 3 and 4 entirely.
    bool skip_config_files = false;

    // Directory to start walk-up from; typically the input file's directory.
    // When empty, the current working directory is used.
    std::string walk_start_dir;
};

// Parse argc/argv into ConfigSources. Recognizes the flags listed in
// ADR-0008 §"CLI flag mapping". Unknown flags become Diagnostic warnings.
//
// The positional input file path (if present) is returned via out_input_file.
ConfigSources parseCliArgs(int argc,
                           char** argv,
                           std::optional<std::string>& out_input_file,
                           core::AnalysisResult& diagnostics);

// Build the effective Config from all five layers.
//
//   layer 5: defaults     (defaultConfig() seeded with `host`)
//   layer 4: user file    (~/.config/struct-align/config.json or %APPDATA%)
//   layer 3: project file (struct-align.config.json walk-up, or explicit path)
//   layer 2: env vars     (STRUCT_ALIGN_*)
//   layer 1: cli sources  (parameter)
//
// Only filesystem and getenv are read — everything else is parameters. The
// function never throws on user input; bad input becomes a Diagnostic.
core::Config loadConfig(const ConfigSources& sources,
                        const HostInfo& host,
                        core::AnalysisResult& diagnostics);

} // namespace cli
