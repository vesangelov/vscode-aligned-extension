# ADR-0006: Logging strategy

**Status:** Accepted
**Date:** 2026-04-30
**Decision-maker:** Architect (with project owner)

## Context

The C++ core compiles to three deployment targets:
- Native CLI binary (has `stderr`)
- WASM module loaded into the VSCode extension (Emscripten redirects `stderr` to `console.error`, mixed with everything else)
- libclang-based parser invoked as CLI subprocess (its diagnostics need a separate channel)

The header-only constraint forbids linking external logging libraries into core. WASM size budget (≤ 500 KB per [ADR-0001](0001-wasm-integration.md)) penalizes string-formatting machinery in release builds.

Equally important: **logging is for the tool's developer, not the user**. User-facing problems flow through the `Diagnostic` mechanism defined in [ADR-0003](0003-json-schema.md). Mixing the two would either spam the user or leak debug info into JSON output.

## Decision

A **callback-based `Logger` interface** with five severity levels, compile-time filtering, and lazy message formatting. Default behavior is **no-op** — core writes nothing unless the host explicitly wires up a sink.

## Architecture

```
                     Host code (CLI / WASM bindings / extension)
                                       │
                                       │  setLogger(myLogger)
                                       ▼
                ┌────── core::log::set_logger(Logger&) ──────┐
                │                                            │
                │   namespace core::log {                    │
                │     LOG_TRACE(...)   LOG_DEBUG(...)        │
                │     LOG_INFO(...)    LOG_WARN(...)         │
                │     LOG_ERROR(...)                         │
                │   }                                        │
                └────────────────────┬───────────────────────┘
                                     │
                                     ▼
                            User-supplied Logger
                            ┌────────┴─────────┐
                            ▼                  ▼
                    CLI: stderr writer   Extension: VSCode
                                         OutputChannel writer
                                         (or null in production)
```

## Logger interface (rules for the Developer)

```cpp
namespace core::log {

enum class Level : uint8_t { TRACE = 0, DEBUG, INFO, WARN, ERROR, OFF };

struct SourceLoc {
    const char* file;
    int line;
    const char* function;
};

class Logger {
public:
    virtual ~Logger() = default;
    virtual void log(Level lvl, std::string_view msg, SourceLoc where) = 0;
};

void set_logger(Logger* logger);   // nullptr → no-op (default)
Logger* get_logger();              // returns active logger, or no-op singleton
Level get_compile_time_min_level();

}  // namespace core::log
```

### Severity levels — when to use each

| Level | When |
|---|---|
| `TRACE` | Per-token / per-cursor noise. Default OFF in release. Useful inside parser hot loops. |
| `DEBUG` | Per-struct / per-field decisions. Inactive by default but enabled with `--verbose`. |
| `INFO` | Once-per-run lifecycle: "loaded N structs", "using libclang at X". |
| `WARN` | Internal anomaly that doesn't affect correctness (cache miss, fallback path taken). **Not** a user-facing warning — that's a `Diagnostic`. |
| `ERROR` | Internal failure that the host should know about. **Not** a parse error — that's a `Diagnostic`. |
| `OFF` | Compile-time/host-time disable. |

### Macro gating

```cpp
// In a public header that core consumers don't include:
#ifndef STRUCT_ALIGN_LOG_LEVEL
  #if defined(NDEBUG)
    #define STRUCT_ALIGN_LOG_LEVEL 2  // INFO and above in release
  #else
    #define STRUCT_ALIGN_LOG_LEVEL 1  // DEBUG and above in debug
  #endif
#endif

#define LOG_TRACE(...) LOG_AT(::core::log::Level::TRACE, __VA_ARGS__)
// ... etc.
```

`LOG_AT` expands to **nothing** if the level is below `STRUCT_ALIGN_LOG_LEVEL`. Zero runtime cost, zero binary size impact for filtered-out calls.

### Lazy formatting

The macro must not evaluate arguments unless the level passes both the compile-time and runtime filters:

```cpp
#define LOG_AT(lvl, ...)                                               \
  do {                                                                 \
    if constexpr (static_cast<int>(lvl) >= STRUCT_ALIGN_LOG_LEVEL) {   \
      auto* _lg = ::core::log::get_logger();                           \
      if (_lg && lvl >= _lg->min_level()) {                            \
        _lg->log(lvl, ::core::log::format(__VA_ARGS__),                \
                 {__FILE__, __LINE__, __func__});                      \
      }                                                                \
    }                                                                  \
  } while (0)
```

This guarantees `LOG_TRACE("walking " << huge_string)` allocates nothing when TRACE is off.

### Default formatter

A tiny `std::ostringstream`-based formatter is shipped in core. **No `<format>` (C++20 in some compilers buggy/heavy) and no fmt dep.** When C++23 / robust `<format>` is universal, revisit.

## Boundaries between Logger and Diagnostic (mandatory)

| Concern | Mechanism | Visibility |
|---|---|---|
| User-facing message ("type Foo not found") | `Diagnostic` ([ADR-0003](0003-json-schema.md)) | JSON output, extension UI |
| Internal trace ("entering parseClass for Foo") | `Logger` | stderr / OutputChannel / dev only |
| Internal anomaly ("cache miss for X") | `Logger` at WARN level | dev only |
| Tool-detected bad input ("malformed annotation `// @struct-align: …`") | `Diagnostic` with code `ANNOTATION_PARSE_ERROR` | user |

**Rule:** if a user could ever care about a message, it's a Diagnostic. If only a tool maintainer would care, it's a log line. When in doubt → Diagnostic.

## Host wiring guidelines

| Target | Recommended sink | Default behavior |
|---|---|---|
| CLI (default) | Write to `stderr`, level INFO | INFO+ to stderr; `--verbose` lowers to DEBUG; `--quiet` raises to ERROR |
| CLI (`--log-file=path`) | Write to file, level DEBUG | Useful for bug reports |
| WASM in VSCode (production) | No-op logger | Zero overhead |
| WASM in VSCode (dev / `structAlign.devLogging: true`) | VSCode OutputChannel "Struct Align" | Help debug extension issues |
| Tests | Capturing logger asserts on log content where relevant | Most tests: no-op |

## Consequences

- Core never writes to stdout/stderr directly. All output for the user goes through the Diagnostic channel; all introspection goes through the Logger interface.
- Adding a new log call site is a one-line `LOG_DEBUG(...)` — no plumbing through every signature.
- Performance: TRACE/DEBUG paths are zero-cost in release builds (compile-time gated).
- Testability: tests can install a recording Logger and assert on log content where it matters.

## What this does NOT decide

- Log message content stability (logs are NOT a contract; messages can change freely).
- Structured logging (key-value pairs). Free-form strings for v1; revisit if tooling around log analysis appears.

## References
- [ADR-0001](0001-wasm-integration.md) — WASM size budget
- [ADR-0003](0003-json-schema.md) — Diagnostic shape (the user-facing channel)
