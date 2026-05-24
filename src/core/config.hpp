#pragma once

#include "core/log.hpp"
#include "core/types.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

// Effective configuration after the 5-level cascade — ADR-0008.
//
// All fields are populated; defaults are explicit (no `optional` for required
// values). The loader (loadConfig — implemented in a follow-up) merges CLI
// flags > env vars > project file > user-global file > built-in defaults
// into this single struct, which is then passed by const reference into the
// parser, optimizer, reporter, etc.

namespace core
{

enum class Variant : std::uint8_t
{
    Lightweight = 0, // Variant A: WASM, regex/string-based parser
    Libclang = 1     // Variant B: CLI subprocess, full C++ frontend
};

enum class StdlibImpl : std::uint8_t
{
    Libstdcxx = 0, // GCC default; default on Linux
    Libcxx = 1,    // LLVM/Apple default; default on macOS
    MsvcStl = 2    // MSVC default; default on Windows
};

enum class OutputFormat : std::uint8_t
{
    Text = 0,
    Json = 1
};

struct LibclangConfig
{
    std::optional<std::string> path;             // explicit libclang location
    std::optional<std::string> compile_commands; // explicit path to JSON DB
    std::size_t timeout_seconds = 5;
};

// Disk-cache settings for libclang Variant B (ADR-0004 Phase 4.5).
// Disabled by default in v1 — opt-in via --cache or settings cascade.
// Only affects --json output mode; text mode bypasses cache.
struct CacheConfig
{
    bool enabled = false;
    std::optional<std::string> dir; // explicit cache directory; default is OS-specific
};

struct LoggingConfig
{
    log::Level level = log::Level::Info;
};

struct OutputConfig
{
    OutputFormat format = OutputFormat::Text;
    double padding_percentage_threshold = 5.0; // ADR-0010 Q6

    // When true, the CLI returns a non-zero exit code if any struct in the
    // result has a reorder opportunity (i.e., `bytes_saved > 0`). Designed
    // for pre-commit hooks and CI: "fail the commit if any struct wastes
    // bytes above the threshold". Errors still always trigger non-zero exit
    // regardless of this flag.
    bool strict = false;
};

// Custom type registry entry — ADR-0005 layer 7.
struct ConfigTypeEntry
{
    std::size_t size;
    std::size_t align;
};

struct Config
{
    TargetPlatform platform = TargetPlatform::X86_64_LINUX;
    Variant variant = Variant::Lightweight;
    StdlibImpl stdlib_impl = StdlibImpl::Libstdcxx;
    std::map<std::string, ConfigTypeEntry> types; // user-defined type registrations
    LibclangConfig libclang;
    LoggingConfig logging;
    OutputConfig output;
    CacheConfig cache;
};

// Default constructor returns the layer-5 (built-in) Config. Layer 1–4 loaders
// (planned) merge into a Config seeded from this.
inline Config defaultConfig()
{
    return Config{};
}

} // namespace core
