# ADR-0008: Configuration management

**Status:** Accepted
**Date:** 2026-04-30
**Decision-maker:** Architect (with project owner)

## Context

Configuration sources for the project:
- CLI flags (`--platform`, `--json`, `--config`, `--libclang-path`, …)
- Environment variables (`STRUCT_ALIGN_LIBCLANG`, `STRUCT_ALIGN_PLATFORM`, …)
- Project config file (custom types per [ADR-0005](0005-custom-types-strategy.md), libclang options per [ADR-0004](0004-libclang-variant-b.md))
- User-global config file (personal defaults across projects)
- VSCode settings (`structAlign.*` namespace)
- Built-in defaults (host OS, lightweight variant)

Without an explicit precedence model, users will spend 30 minutes wondering why `--platform=linux` doesn't override their `settings.json`.

## Decision

A **5-level layered cascade** with strict precedence (highest layer wins per key), JSON file format with `schema_version`, automatic project-config discovery via walk-up.

## Precedence (highest → lowest)

```
┌────────────────────────────────────────────────────────────────┐
│ 1. CLI flags                                                   │
│    --platform=linux  --variant=libclang  --config=./other.json │
├────────────────────────────────────────────────────────────────┤
│ 2. Environment variables                                       │
│    STRUCT_ALIGN_PLATFORM=linux                                 │
│    STRUCT_ALIGN_LIBCLANG=/opt/llvm/lib/libclang.so             │
├────────────────────────────────────────────────────────────────┤
│ 3. Project config file (auto-discovered or --config <path>)    │
│    ./struct-align.config.json (walk up to repo root)           │
├────────────────────────────────────────────────────────────────┤
│ 4. User-global config file                                     │
│    Linux/Mac: $XDG_CONFIG_HOME/struct-align/config.json        │
│               (default ~/.config/struct-align/config.json)     │
│    Windows:   %APPDATA%\struct-align\config.json               │
├────────────────────────────────────────────────────────────────┤
│ 5. Built-in defaults                                           │
│    platform = host OS, variant = lightweight, etc.             │
└────────────────────────────────────────────────────────────────┘
```

Merging is **per-key, not per-file** — a project file that sets only `platform` does not erase a user-global `libclang.path`.

For object-valued keys (e.g., `types`):
- **Object merge** (deep) for `types` — multiple sources can contribute custom-type entries; later layers override per type name.
- **Replace** (shallow) for everything else — e.g., `libclang` block in CLI flags fully replaces, not merges with, project config.

## Project config file discovery

When no `--config <path>` is supplied:

1. Start from the directory of the **input source file** (not the CWD).
2. Walk upward, looking for **either** `struct-align.config.json` **or** `.struct-align.json` (dot-prefixed variant for users who prefer it).
3. Stop at the first match.
4. Stop at any of:
   - A directory containing `.git/`
   - A directory containing `.struct-align-root` (explicit boundary marker for monorepos)
   - The filesystem root
5. If no file found: skip layer 3 silently (no diagnostic — having no project config is normal).

If `--config <path>` is supplied: load **only** that file at layer 3; do not walk.

## File format

```jsonc
{
  "schema_version": "1.0.0",          // semver, same versioning policy as ADR-0003
  "platform": "x86_64-linux",         // optional; default = host OS
  "variant": "lightweight",           // "lightweight" | "libclang"
  "stdlib_impl": "libstdcxx",         // "libstdcxx" | "libcxx" | "msvc-stl"
                                      //   default per host: Linux→libstdcxx, Mac→libcxx, Windows→msvc-stl
                                      //   selects Variant A's stdlib heuristic table column (ADR-0005)
  "types": {                          // ADR-0005 type registry
    "MyOpaqueType":      { "size": 24, "align": 8 },
    "trading::OrderId":  { "size": 16, "align": 8 }
  },
  "libclang": {                       // ADR-0004
    "path": "/opt/llvm/lib/libclang.so",
    "compile_commands": "build/compile_commands.json",
    "timeout_seconds": 5
  },
  "logging": {                        // ADR-0006
    "level": "info"                   // "trace" | "debug" | "info" | "warn" | "error" | "off"
  },
  "output": {
    "format": "text",                 // "text" | "json"
    "padding_percentage_threshold": 10  // suggest reorder only if padding ≥ N%
  }
}
```

A separate JSON Schema file lives at [docs/schema/struct-align.config.schema.json](../schema/struct-align.config.schema.json) (to be authored), validated in CI like the output schema.

## CLI flag mapping

CLI flags map 1:1 to config keys, with kebab-case:

| Flag | Config key |
|---|---|
| `--platform=<p>` | `platform` |
| `--variant=<v>` | `variant` |
| `--stdlib-impl=<i>` | `stdlib_impl` |
| `--libclang-path=<p>` | `libclang.path` |
| `--compile-commands=<p>` | `libclang.compile_commands` |
| `--timeout=<sec>` | `libclang.timeout_seconds` |
| `--log-level=<l>` | `logging.level` |
| `--json` | `output.format = "json"` |
| `--threshold=<n>` | `output.padding_percentage_threshold` |
| `--config=<path>` | (selects layer-3 source — not a config key itself) |
| `--no-config` | Skip layers 3 and 4 (built-ins + env + flags only — useful for CI determinism) |

## Environment variable mapping

Convention: `STRUCT_ALIGN_<UPPERCASE_KEY>`, with `__` (double underscore) representing nested key separators:

| Env var | Config key |
|---|---|
| `STRUCT_ALIGN_PLATFORM` | `platform` |
| `STRUCT_ALIGN_VARIANT` | `variant` |
| `STRUCT_ALIGN_STDLIB_IMPL` | `stdlib_impl` |
| `STRUCT_ALIGN_LIBCLANG__PATH` | `libclang.path` |
| `STRUCT_ALIGN_LIBCLANG__COMPILE_COMMANDS` | `libclang.compile_commands` |
| `STRUCT_ALIGN_LOGGING__LEVEL` | `logging.level` |

`types` is **not** exposed via env vars (it's a structured map; would be ugly).

## VSCode extension wiring

The extension translates VSCode settings under `structAlign.*` into the active variant's call protocol:

- **Variant A (WASM, in-process):** translates settings into a `Config` object passed via embind to the loaded WASM module. **No subprocess is spawned.** All exchange is in-process JS ↔ WASM.
- **Variant B (libclang, subprocess):** translates settings into CLI flags when spawning the `struct-align --mode=clang` subprocess.

Both paths produce the same effective `Config`; only the delivery mechanism differs.

VSCode settings ↔ config key mapping is 1:1:

| VSCode setting | Config key |
|---|---|
| `structAlign.platform` | `platform` |
| `structAlign.variant` | `variant` |
| `structAlign.libclang.path` | `libclang.path` |
| `structAlign.deepAnalysis` | `output.format` and trigger ([ADR-0004](0004-libclang-variant-b.md)) |
| `structAlign.paddingThreshold` | `output.padding_percentage_threshold` |

The extension does **not** read or write `struct-align.config.json` itself. The user manages that file by hand (or other tooling). This avoids "the extension just changed my checked-in config" surprises.

## Implementation rules for the Developer

1. **Single `Config` struct** in `src/core/config.hpp` — fully populated, no `optional` fields, all defaults explicit.
2. **`ConfigLoader`** is a free function: `Config loadConfig(const ConfigSources& sources, AnalysisResult& diagnostics)`.
   - Pure: input → output. No globals, no I/O hidden inside.
   - Diagnostics emitted (not thrown) for: unreadable files, schema-invalid content, unknown keys (warning, not error — forward compat), version mismatch.
3. **Validation:**
   - Validate parsed JSON against `struct-align.config.schema.json` in dev builds (gated by `STRUCT_ALIGN_VALIDATE_CONFIG` macro).
   - In release: tolerate unknown keys (warn-and-continue), but reject invalid types/values for known keys (error).
4. **Schema version handling:** parser accepts the same major version. Different major → emit error, refuse to apply that layer. Equal major / different minor → accept (additive changes).
5. **Effective config logging:** when `logging.level <= debug`, emit a single `LOG_DEBUG` line listing the effective config and which layer set each key. Critical for diagnosing precedence confusion.
6. **No mutable globals.** Config is loaded once, passed by const reference everywhere. No `setConfigField()` later in execution.

## Examples — resolution walkthrough

```
Input file:   /home/me/proj/src/Order.hpp
CLI:          struct-align --platform=linux Order.hpp
Env:          STRUCT_ALIGN_LOGGING__LEVEL=debug
Project file: /home/me/proj/struct-align.config.json
              { "platform": "x86_32",
                "libclang": { "path": "/usr/lib/.../libclang.so" } }
User file:    /home/me/.config/struct-align/config.json
              { "logging": { "level": "warn" } }

Effective Config:
  platform        = "linux"                       ← layer 1 (CLI)
  logging.level   = "debug"                       ← layer 2 (env)
  libclang.path   = "/usr/lib/.../libclang.so"    ← layer 3 (project)
  variant         = "lightweight"                 ← layer 5 (default)
  // user-global "logging.level=warn" was overridden by env var
```

## Consequences

- One config struct, one source of truth at runtime.
- Determinism for CI: `--no-config` produces reproducible behavior independent of user environment.
- Per-project customization without polluting source files (custom-type registry lives in config, not in `// @struct-align:` annotations everywhere).
- VSCode extension and CLI agree on every setting — same key names, same precedence.

## What this does NOT decide

- Whether to support multi-project / workspace configs in VSCode (a workspace with multiple roots, each with its own `struct-align.config.json`). MVP: single-root only; revisit if requested.
- Schema migration tooling for breaking config changes. Defer until v2 actually breaks something.

## References
- [ADR-0003](0003-json-schema.md) — versioning policy template
- [ADR-0004](0004-libclang-variant-b.md) — `libclang` config block
- [ADR-0005](0005-custom-types-strategy.md) — `types` config block
- [ADR-0006](0006-logging.md) — `logging` config block
