# ADR-0001: WASM as the integration mechanism between C++ core and VSCode extension

**Status:** Accepted
**Date:** 2026-04-30
**Decision-maker:** Architect (with project owner)

## Context

The VSCode extension (TypeScript) must call into the C++ analysis core (Variant A — real-time, on every keystroke). Three integration mechanisms were considered.

## Options

| Option | Pros | Cons |
|---|---|---|
| **A. Spawn CLI per request** | Simplest. Reuses CLI binary. No new build target. | Process-spawn cost ~10–50 ms × every keystroke = unusable for real-time analysis. JSON over stdout adds parsing overhead. Forces serialization of every input. |
| **B. WASM module loaded into extension** | In-process call latency < 1 ms. Single deployment artifact (one `.wasm` works on Linux/macOS/Windows × x64/arm64). No external dependencies for the user. | Build pipeline complexity (Emscripten). Larger initial extension size. Exception support adds binary size. |
| **C. Native node addon (N-API)** | Native speed. Direct C++ ↔ JS interop. | Requires prebuilt binaries per OS × arch (≥ 6 binaries). Postinstall complexity. Not portable to web-based VSCode (vscode.dev). |

## Decision

**Option B — WASM**, compiled via **Emscripten**.

CLI binary remains as a separate target for headless use (CI integration, scripts). Same C++ source feeds both targets.

## Consequences & implementation rules for the Developer

### Build pipeline
- Emscripten toolchain pinned to **`emsdk 3.1.74`** (LTS at the time of writing). The version is stored as `EMSCRIPTEN_VERSION` in `cmake/toolchain/Emscripten.cmake` and verified at CMake configure time. CI installs this exact version; any bump is a separate PR with measured size/perf delta.
- CMake supports both native and Emscripten builds via the `emcmake` wrapper.
- Build outputs:
  - Native: `build/cli/struct-align` executable
  - WASM: `build/wasm/struct_align.wasm` + `struct_align.js` glue
- Both built in CI on every PR.

### WASM module configuration
- `MODULARIZE=1` — module is loaded asynchronously, returns a Promise.
- `EXPORT_ES6=1` — ES6 module output for clean import in the extension.
- `ENVIRONMENT=web,node` — works in both VSCode and headless tests.
- `ALLOW_MEMORY_GROWTH=1` — allow heap to grow if a large file is analyzed.
- `-Oz` for size optimization in release builds.

### API surface
- Use **embind** (not raw `extern "C"`) for clean C++ class/struct exposure to JS.
- Exposed entry points (final names TBD by Developer):
  - `analyzeSource(sourceText: string, platform: string): AnalysisResult`
  - `analyzeFile(path: string, platform: string): AnalysisResult` — only for Node-based tests; not exposed in the extension build (no FS access in browser).
- All return values match the JSON schema defined in [ADR-0003](0003-json-schema.md). Embind serializes structs to JS objects; the extension serializes to JSON only when a file dump is requested.

### Loading & lifecycle in the extension
- Lazy load on first analysis request; cache the loaded module for the lifetime of the extension host.
- If load fails: show a single error toast with link to docs; disable real-time analysis until reload.

### Size budget
- **Measured artefact:** the gzipped sum of the emitted `.wasm` binary AND the emitted JS glue file (`struct_align.js`). External dependencies of the VSCode extension (e.g., the `vscode` SDK) are NOT counted.
- **Budget:** ≤ 500 KB.
- **Components contributing to size:** core code + embind runtime (~30 KB) + exception tables (~10–15 KB) + libc++/libc bits Emscripten links in. Plan for the budget being tight; profile early.
- Check size in CI; fail the build on regression > 10% versus the `main` baseline.

### Threading
- **Single-threaded.** `pthread`-style WASM threads require SharedArrayBuffer + COOP/COEP headers, which VSCode webviews handle inconsistently. Analysis is fast enough single-threaded.

### Exception handling
- Project is C++20 → `std::expected` not available standard.
- Decision: **keep exceptions** in the core for now. Accept the size cost of `-fexceptions` (~10–15 KB).
- Re-evaluate when migrating to C++23, or earlier if the size budget is breached. At that point, consider a custom `Result<T, Error>` type.

### Fallback strategy
- For Phase 3 MVP: **no runtime fallback**. WASM either loads or analysis is disabled.
- If users on exotic platforms report failures, revisit in Phase 5 with a CLI-spawn fallback.

### What this does NOT decide
- Variant B (libclang) integration — see [ADR-0004](0004-libclang-variant-b.md). Variant B does not run via WASM.

## References
- [PROJECT_PLAN.md](../../PROJECT_PLAN.md) — original ambiguity on WASM vs CLI spawn
- Emscripten docs: https://emscripten.org/docs/
- embind: https://emscripten.org/docs/porting/connecting_cpp_and_javascript/embind.html
