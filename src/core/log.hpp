#pragma once

#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

// Callback-based logging — ADR-0006.
//
// Logger is a separate channel from Diagnostic (ADR-0003 / ADR-0007):
//   * Diagnostic = user-facing, ends up in JSON output.
//   * Logger     = developer-facing, host-controlled sink (stderr / VSCode
//                  OutputChannel / null in production).
//
// The macros below emit log calls; compile-time gating via STRUCT_ALIGN_LOG_LEVEL
// keeps filtered-out paths zero-cost (the call site does not even evaluate
// its arguments).
//
// PascalCase enum values avoid clashing with the `ERROR` macro defined by
// <wingdi.h> on Windows.

namespace core::log
{

enum class Level : std::uint8_t
{
    Trace = 0,
    Debug = 1,
    Info = 2,
    Warn = 3,
    Error = 4,
    Off = 5
};

struct SourceLoc
{
    const char* file;
    int line;
    const char* function;
};

class Logger
{
public:
    virtual ~Logger() = default;
    virtual void log(Level lvl, std::string_view msg, SourceLoc where) = 0;

    // Per-instance runtime threshold. Defaults to Trace = "accept everything";
    // host can subclass to filter further.
    virtual Level min_level() const
    {
        return Level::Trace;
    }
};

namespace detail
{

inline Logger*& active_logger_storage()
{
    static Logger* instance = nullptr;
    return instance;
}

} // namespace detail

// Set the active logger; pass nullptr (or never call) for the no-op default.
// Not thread-safe — register once at process startup.
inline void set_logger(Logger* logger)
{
    detail::active_logger_storage() = logger;
}

inline Logger* get_logger()
{
    return detail::active_logger_storage();
}

// Lazy formatter — invoked only when a log call passes both the compile-time
// and runtime level filters. Uses ostringstream to avoid an external dep
// (no fmt, no <format>) per ADR-0006.
template <typename... Args>
inline std::string format(Args&&... args)
{
    std::ostringstream oss;
    (oss << ... << std::forward<Args>(args));
    return oss.str();
}

} // namespace core::log

// Compile-time level filter. Calls below STRUCT_ALIGN_LOG_LEVEL evaluate to
// nothing — the macro arguments are not evaluated.
//
// Default: INFO+ in release, DEBUG+ in debug. Override via -DSTRUCT_ALIGN_LOG_LEVEL=N
// where N is 0 (Trace) ... 5 (Off).
#ifndef STRUCT_ALIGN_LOG_LEVEL
#if defined(NDEBUG)
#define STRUCT_ALIGN_LOG_LEVEL 2
#else
#define STRUCT_ALIGN_LOG_LEVEL 1
#endif
#endif

#define STRUCT_ALIGN_LOG_AT(lvl, ...)                                                              \
    do                                                                                             \
    {                                                                                              \
        if constexpr (static_cast<int>(lvl) >= STRUCT_ALIGN_LOG_LEVEL)                             \
        {                                                                                          \
            auto* _struct_align_lg = ::core::log::get_logger();                                    \
            if (_struct_align_lg && lvl >= _struct_align_lg->min_level())                          \
            {                                                                                      \
                _struct_align_lg->log(lvl,                                                         \
                                      ::core::log::format(__VA_ARGS__),                            \
                                      ::core::log::SourceLoc{ __FILE__, __LINE__, __func__ });     \
            }                                                                                      \
        }                                                                                          \
    } while (0)

#define LOG_TRACE(...) STRUCT_ALIGN_LOG_AT(::core::log::Level::Trace, __VA_ARGS__)
#define LOG_DEBUG(...) STRUCT_ALIGN_LOG_AT(::core::log::Level::Debug, __VA_ARGS__)
#define LOG_INFO(...) STRUCT_ALIGN_LOG_AT(::core::log::Level::Info, __VA_ARGS__)
#define LOG_WARN(...) STRUCT_ALIGN_LOG_AT(::core::log::Level::Warn, __VA_ARGS__)
#define LOG_ERROR(...) STRUCT_ALIGN_LOG_AT(::core::log::Level::Error, __VA_ARGS__)
