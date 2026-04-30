# ADR-0004: libclang-based deep analysis (Variant B)

**Status:** Accepted
**Date:** 2026-04-30
**Decision-maker:** Architect (with project owner)

## Context

Variant A (lightweight regex parser, runs in WASM) is fast but limited — it cannot resolve user-defined types, templates, typedefs, inheritance, macros, or any construct requiring semantic analysis. For accurate results on real-world C++ code, we need a full C++ frontend.

[PROJECT_PLAN.md:24-26](../../PROJECT_PLAN.md) names libclang as the Variant B engine. The plan was a one-liner. This ADR makes the technical plan concrete.

## Why libclang (not alternatives)

| Option | Verdict |
|---|---|
| **libclang** | ✅ Mature C API, stable across LLVM versions, full C++ support, AST cursors are well-documented. |
| **clang LibTooling** | C++ API, more powerful but unstable across LLVM versions; overkill for our needs. |
| **clangd LSP** | Designed for editors; protocol overhead. Could add later as an alternative. |
| **Tree-sitter (deep mode)** | Faster than libclang but cannot resolve types. Same limitations as Variant A. |
| **Build a C++ parser from scratch** | Decade-long project. Reject. |

## Decision

**Use libclang via its C API.** Variant B runs **only in the CLI binary**, invoked from the VSCode extension as a subprocess for on-save / on-demand analysis.

### Why not WASM for Variant B

- libclang itself is ~50 MB and depends on LLVM internals that don't compile cleanly to WASM at this scale.
- Even if it did, downloading 50 MB on extension install is not acceptable.
- libclang requires file-system access for include resolution — incompatible with browser WASM sandbox.
- Therefore: **Variant B = spawn CLI subprocess**. Latency budget (1–3 s on save) is acceptable.

### Architecture diagram

```
┌─────────────────── VSCode extension ───────────────────┐
│                                                        │
│  Variant A (real-time)        Variant B (on save)      │
│       │                            │                   │
│       ▼                            ▼                   │
│   WASM module             spawn(struct-align           │
│   (in-process)              --mode=clang ...)          │
│       │                            │                   │
└───────┼────────────────────────────┼───────────────────┘
        │                            │
   src/parser/                  src/parser/
   lightweight_parser.hpp       libclang_parser.{hpp,cpp}
        │                            │
        └─────────────► src/core/optimizer.hpp ◄─────────┘
                              │
                       src/core/reporter.hpp
                              │
                              ▼
                       JSON (ADR-0003)
```

## Phased implementation plan

### Phase 4.0 — Spike (1–2 days)
**Goal:** validate that libclang can extract everything we need.
- Standalone proof-of-concept: parse a single `.hpp`, dump every `CXCursor_StructDecl`, walk fields, print `name`, `type`, `size_in_bytes`, `align_of`, `offset_of`.
- Use `clang_getCursorKindSpelling`, `clang_Type_getSizeOf`, `clang_Type_getAlignOf`, `clang_Type_getOffsetOf`.
- No CMake integration yet. Single `.cpp` linked manually.
- Deliverable: a Markdown note with timing, AST findings, and any blockers.
**Exit criterion:** PoC works on at least three real-world headers (e.g., one stdlib, one project-internal, one with templates).

### Phase 4.1 — CMake integration & finding libclang
- `find_package(Clang)` or manual probe via `LLVM_CONFIG_EXECUTABLE`.
- New CMake option: `BUILD_LIBCLANG_PARSER` (default `OFF`). When `ON`, the CLI gains the `--mode=clang` flag.
- Runtime libclang lookup priority:
  1. `STRUCT_ALIGN_LIBCLANG` env var
  2. `--libclang-path` CLI flag
  3. System default (`/usr/lib/x86_64-linux-gnu/libclang.so.1`, `/Library/Developer/CommandLineTools/usr/lib/libclang.dylib`, `C:\Program Files\LLVM\bin\libclang.dll`)
  4. Fail with a clear error and instructions per OS.

### Phase 4.2 — Compilation database support
- Read `compile_commands.json` to recover correct include paths, defines, `-std=...`.
- Search order (relative to input file):
  1. Same directory
  2. `build/`, `build-debug/`, `out/`
  3. Walk up to repo root
- If not found: parse with default flags (`-std=c++20`) and emit `WARNING: no compile_commands.json found; results may be inaccurate`.
- User can override via `--compile-commands /path/to/compile_commands.json`.

### Phase 4.3 — AST traversal & extraction
- Visit `CXCursor_StructDecl`, `CXCursor_ClassDecl`, `CXCursor_UnionDecl`.
- For each, walk children for `CXCursor_FieldDecl` (skip methods, statics, typedefs).
- Per field, extract:
  - `clang_getCursorSpelling` → name
  - `clang_getCursorType` → `CXType`
  - `clang_Type_getSizeOf`, `clang_Type_getAlignOf` → metrics (already final, no need for our `getTypeInfo`)
  - `clang_Type_getOffsetOf(parent, "fieldName")` → offset (cross-checks our optimizer)
  - `clang_getCursorLocation` → source line/column
- Templates: skip uninstantiated templates (no concrete size). Report as `UNSUPPORTED_FEATURE` warning.
- Bitfields: detect via `clang_Cursor_isBitField`; record bit width via `clang_getFieldDeclBitWidth`.

### Phase 4.4 — Error recovery
- libclang continues parsing after errors → collect all `CXDiagnostic`s.
- Map severity: `CXDiagnostic_Error` → JSON `error`, `CXDiagnostic_Warning` → JSON `warning`.
- If at least one struct was extracted despite errors → exit 0 with diagnostics in output.
- If no structs extracted → exit 1, all diagnostics in output.

### Phase 4.5 — Caching (optional, defer until measured)
- File-mtime + dependency-mtime → cached AnalysisResult.
- Cache directory: `~/.cache/struct-align/` (Linux/Mac) or `%LOCALAPPDATA%\struct-align\` (Windows).
- Skip caching in MVP; add only if profiling shows it's the bottleneck.

### Phase 4.6 — Extension integration
- New extension setting: `structAlign.deepAnalysis: "on-save" | "on-demand" | "off"`.
- Subprocess invocation:
  ```
  struct-align --mode=clang --json --platform=<detected> <file>
  ```
- Stream output via stdout; parse JSON (ADR-0003). 5 second timeout.
- Concurrent invocations: cancel previous if new request arrives (`AbortController` + child kill).

## Platform support — first-class on Linux, macOS, AND Windows

Variant B must work on all three OSes from MVP. None is deferred to v2. Each OS has its own discovery path.

### Linux
- Default search paths:
  - `/usr/lib/x86_64-linux-gnu/libclang.so.1` (Debian/Ubuntu)
  - `/usr/lib64/libclang.so` (RHEL/Fedora)
  - `/usr/lib/libclang.so` (Arch)
- Installation guidance (in error message): `apt install libclang-dev` / `dnf install clang-devel` / `pacman -S clang`.

### macOS
- Default search paths:
  - `/Library/Developer/CommandLineTools/usr/lib/libclang.dylib` (Xcode CLT)
  - `/Applications/Xcode.app/Contents/Developer/Toolchains/XcodeDefault.xctoolchain/usr/lib/libclang.dylib`
  - `/opt/homebrew/opt/llvm/lib/libclang.dylib` (Homebrew, Apple Silicon)
  - `/usr/local/opt/llvm/lib/libclang.dylib` (Homebrew, Intel)
- Installation guidance: `xcode-select --install` (default Apple toolchain) or `brew install llvm`.
- Apple Silicon vs Intel: probe both `/opt/homebrew` and `/usr/local` paths; correct one resolves at runtime.

### Windows
- Default search paths:
  - `C:\Program Files\LLVM\bin\libclang.dll` (official LLVM installer)
  - `%ProgramFiles%\LLVM\bin\libclang.dll` (locale-safe variant)
  - `<VSInstallDir>\VC\Tools\Llvm\bin\libclang.dll` (Visual Studio bundled LLVM, when present)
  - `<VSInstallDir>\VC\Tools\Llvm\x64\bin\libclang.dll` (newer VS)
  - Anything reachable via `PATH`
- Detection helpers:
  - Walk `vswhere.exe` output to locate Visual Studio installs and check for bundled LLVM.
  - Read registry key `HKLM\SOFTWARE\LLVM\LLVM` for `winget`/installer-recorded path.
- Installation guidance: `winget install LLVM.LLVM`, or download from <https://releases.llvm.org/>.
- Path handling: use wide-char Win32 APIs (`LoadLibraryW`) — paths can contain non-ASCII characters in user profile names.
- Path separator normalization in `compile_commands.json` (forward vs backslashes).

### CI coverage

The `native-linux` / `native-mac` / `native-windows` jobs defined in [ADR-0011 §"CI pipeline"](0011-phase-0-setup.md) are the source of truth for Variant B testing. Each native job builds with `BUILD_LIBCLANG_PARSER=ON`, runs the libclang test suite, and provides the libclang installation per OS:

- Ubuntu (`ubuntu-22.04`): `apt install libclang-dev`
- macOS (`macos-14`): Xcode CLT bundled libclang
- Windows (`windows-2022`): `choco install llvm` (faster than `winget` in CI)

A PR that breaks any of the three is **not mergeable** — Windows is not best-effort. CI matrix changes happen in [ADR-0011](0011-phase-0-setup.md), not here.

## Risks & mitigations

| Risk | Mitigation |
|---|---|
| libclang version drift (14, 16, 17, 18) | Pin to API features in 14+; CI tests ≥ 2 versions per OS |
| Windows libclang detection edge cases (non-standard installs) | Explicit `--libclang-path` flag + `STRUCT_ALIGN_LIBCLANG` env var as escape hatches |
| Path separator / encoding bugs on Windows | Use wide-char APIs throughout; normalize to forward slashes inside JSON output |
| `compile_commands.json` paths are POSIX-style on Windows | Accept both separators when matching the input file path |
| Parsing time on large headers > 5 s | 5 s timeout (configurable via `--timeout=<sec>`); emit `TIMEOUT` diagnostic |
| Memory consumption (entire TU loaded) | Subprocess isolation contains it — extension kills on cancel/exit |
| `compile_commands.json` missing | Emit `COMPILE_DB_MISSING` warning + degraded-mode parse |
| Apple Silicon vs Intel path divergence | Probe both Homebrew prefixes at runtime |

## Consequences & implementation rules for the Developer

1. Variant B code lives **only** in `src/parser/libclang_parser.{hpp,cpp}`. The core remains libclang-free.
2. Variant B is **not** header-only — it's compiled into the CLI binary, never into the WASM module.
3. CMake gating: `if(BUILD_LIBCLANG_PARSER) … target_link_libraries(struct-align PRIVATE libclang) … endif()`.
4. Extract a stable adapter interface: `std::vector<StructAnalysis> parseFile(path, options)` — both parsers conform, optimizer consumes the same shape.
5. Do not start coding until **Phase 4.0 spike** is complete and reviewed.
6. Do not start Phase 4 at all until Phases 1–3 are merged.

## References
- libclang Python bindings reference (good for API discovery): https://libclang.readthedocs.io/
- libclang C API: `Index.h` in the LLVM source tree
- compile_commands.json spec: https://clang.llvm.org/docs/JSONCompilationDatabase.html
