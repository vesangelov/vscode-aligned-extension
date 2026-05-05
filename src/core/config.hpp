#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include "core/log.hpp"
#include "core/types.hpp"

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
    Libclang    = 1  // Variant B: CLI subprocess, full C++ frontend
};

enum class StdlibImpl : std::uint8_t
{
    Libstdcxx = 0, // GCC default; default on Linux
    Libcxx    = 1, // LLVM/Apple default; default on macOS
    MsvcStl   = 2  // MSVC default; default on Windows
};

enum class OutputFormat : std::uint8_t
{
    Text = 0,
    Json = 1
};

struct LibclangConfig
{
    std::optional<std::string> path;              // explicit libclang location
    std::optional<std::string> compile_commands;  // explicit path to JSON DB
    std::size_t                timeout_seconds = 5;
};

struct LoggingConfig
{
    log::Level level = log::Level::Info;
};

struct OutputConfig
{
    OutputFormat format                       = OutputFormat::Text;
    double       padding_percentage_threshold = 5.0;  // ADR-0010 Q6
};

// Custom type registry entry — ADR-0005 layer 7.
struct ConfigTypeEntry
{
    std::size_t size;
    std::size_t align;
};

struct Config
{
    TargetPlatform                          platform     = TargetPlatform::X86_64_LINUX;
    Variant                                 variant      = Variant::Lightweight;
    StdlibImpl                              stdlib_impl  = StdlibImpl::Libstdcxx;
    std::map<std::string, ConfigTypeEntry>  types;     // user-defined type registrations
    LibclangConfig                          libclang;
    LoggingConfig                           logging;
    OutputConfig                            output;
};

// Default constructor returns the layer-5 (built-in) Config. Layer 1–4 loaders
// (planned) merge into a Config seeded from this.
inline Config defaultConfig() { return Config{}; }

} // namespace core
