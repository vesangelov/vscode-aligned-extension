# Architect Handoff — struct-align

> **Read this first.** It maps thirteen ADRs in [docs/adr/](docs/adr/) into a concrete build path. Each section points to the specific ADRs that govern its details. When this document and an ADR disagree, the ADR wins (it has the full context).

---

## What you are building

**struct-align** — a C/C++ struct layout analyzer with two surfaces:

1. A CLI binary (`struct-align`) for headless / CI use.
2. A VSCode extension that loads a **WASM module (Variant A)** for real-time analysis on every keystroke and spawns the **CLI with libclang (Variant B)** for definitive deep analysis on save.

Both surfaces share a **header-only C++20 core** that is the single source of truth for layout math. The CLI and WASM module are different build targets of the same source tree.

---

## How to read the planning

| Document | When |
|---|---|
| This file (`HANDOFF.md`) | First — orientation and order |
| [docs/adr/README.md](docs/adr/README.md) | Second — ADR index, scan all titles |
| [docs/adr/0011-phase-0-setup.md](docs/adr/0011-phase-0-setup.md) | Third — Phase 0 cover-to-cover before any code |
| [docs/adr/0010-parser-spec.md](docs/adr/0010-parser-spec.md) | Fourth — parser spec cover-to-cover before Phase 2 |
| Other ADRs | Drill-down as needed |
| [PROJECT_PLAN.md](PROJECT_PLAN.md) | Optional context — original 5-phase outline |
| [TASK_3.md](TASK_3.md), [TASK_4.md](TASK_4.md) | Task-level specs; ADRs supersede these on conflict |

---

## Components — what lives where

Per [ADR-0002](docs/adr/0002-file-structure.md):

| Component | Path | Responsibility | Tech |
|---|---|---|---|
| Core | `src/core/` | Layout math, optimizer, type resolution, diagnostics, Logger, Config, portability | header-only C++20 |
| Lightweight parser | `src/parser/lightweight_parser.hpp` + `lightweight_grammar.hpp` | Variant A: regex/string-based, runs in WASM | header-only C++20 |
| libclang parser | `src/parser/libclang/` | Variant B: full C++ frontend, native only | C++20 + libclang |
| CLI | `src/cli/main.cpp` | Argument parsing, file I/O, output formatting | C++20 |
| WASM bindings | `src/wasm/bindings.cpp` | embind exports for the extension | C++20 + Emscripten |
| Extension | `extension/` | VSCode extension; consumes WASM, spawns CLI for Variant B | TypeScript |

---

## Public interfaces — what to implement

Final names may iterate — these are contracts the Developer commits to.

```cpp
// src/parser/lightweight_parser.hpp — ADR-0010
core::AnalysisResult parseSource(std::string_view source, const ParseOptions& opts);

// src/parser/libclang/libclang_parser.hpp — ADR-0004
core::AnalysisResult parseFile(const std::filesystem::path& path, const ParseOptions& opts);

// src/core/optimizer.hpp — ADR-0005, ADR-0007
core::OptimizationResult optimizeLayout(
    const std::string& struct_name,
    const std::vector<FieldInfo>& fields,
    TargetPlatform platform);

// src/core/reporter.hpp — ADR-0003
std::string toJson(const core::AnalysisResult& r);
std::string toText(const core::AnalysisResult& r);

// src/core/config.hpp — ADR-0008
Config loadConfig(const ConfigSources& sources, AnalysisResult& diagnostics);

// src/core/log.hpp — ADR-0006
namespace core::log {
    void set_logger(Logger* logger);
    Logger* get_logger();
}

// src/wasm/bindings.cpp — ADR-0001 (embind)
core::AnalysisResult analyzeSource(std::string source, std::string platform);
```

---

## Data models — the contracts

| Type | Defined in | ADR |
|---|---|---|
| `Diagnostic` | `src/core/diagnostic.hpp` | [0003](docs/adr/0003-json-schema.md) |
| `AnalysisResult` | `src/core/analysis_result.hpp` | [0007](docs/adr/0007-error-handling.md) |
| `OptimizationResult` (extended) | `src/core/optimizer.hpp` | [0005](docs/adr/0005-custom-types-strategy.md), [0007](docs/adr/0007-error-handling.md) |
| `Config` | `src/core/config.hpp` | [0008](docs/adr/0008-configuration.md) |
| `Logger` | `src/core/log.hpp` | [0006](docs/adr/0006-logging.md) |
| `ParseOptions` | `src/parser/parse_options.hpp` | [0010](docs/adr/0010-parser-spec.md) |
| Existing: `FieldInfo`, `StructLayout`, `TypeInfo`, `PrimitiveType`, `TargetPlatform` | `src/core/types.hpp`, `src/core/layout_engine.hpp` | [0010](docs/adr/0010-parser-spec.md) |

The C++ in-memory shape **mirrors** the JSON output shape — see [ADR-0003](docs/adr/0003-json-schema.md). On-the-wire is just serialization of the in-memory `AnalysisResult`.

---

## Universal constraints (cross-cutting)

Every line of new code respects these. They are non-negotiable.

| Constraint | Why | ADR |
|---|---|---|
| **C++20 standard** — no compiler-specific extensions | Project standard | [0001](docs/adr/0001-wasm-integration.md) |
| **Core is header-only** | Compiles to both native and WASM from same source | [0001](docs/adr/0001-wasm-integration.md), [0002](docs/adr/0002-file-structure.md) |
| **Errors-as-data — never throw on user input** | Matches output schema; reduces WASM exception cost | [0007](docs/adr/0007-error-handling.md) |
| **English only for user-facing strings (v1)** | Marketplace reach; centralized message hooks for future i18n | [0009](docs/adr/0009-i18n.md) |
| **Three platforms (Linux + macOS + Windows) — first-class** | No "we'll fix Windows later" | [0004](docs/adr/0004-libclang-variant-b.md), [0011](docs/adr/0011-phase-0-setup.md), [0013](docs/adr/0013-platform-test-coverage.md) |
| **Honest layout — never silently produce wrong numbers** | A tool that lies is worse than no tool | [0010](docs/adr/0010-parser-spec.md) |
| **Stage 1 of parser is non-negotiable** — strip strings & comments before any regex | False positives in literals are the classic anti-pattern | [0010](docs/adr/0010-parser-spec.md) |
| **Logger ≠ Diagnostic** | User-facing messages and dev introspection are different channels | [0006](docs/adr/0006-logging.md), [0007](docs/adr/0007-error-handling.md) |
| **Single-threaded core** | WASM constraint; no concurrency to manage | [0001](docs/adr/0001-wasm-integration.md), [0006](docs/adr/0006-logging.md) |
| **No mutable globals; Config passed by const ref** | Determinism, testability | [0008](docs/adr/0008-configuration.md) |
| **WASM size budget ≤ 500 KB gzipped (.wasm + JS glue)** | UX target; CI gate | [0001](docs/adr/0001-wasm-integration.md) |
| **Performance: end-to-end ≤ 20 ms for 5 KB source** | Real-time on every keystroke | [0010](docs/adr/0010-parser-spec.md) |

---

## Implementation order — concrete checklist

Estimated total: **3–4 focused weeks** for v1.0 (Phases 0–3). Phase 4 (Variant B / libclang) and Phase 5 (publish) are post-MVP.

### Phase 0 — Setup (~1 focused day) — [ADR-0011](docs/adr/0011-phase-0-setup.md)

1. Create `.editorconfig` (5 min)
2. Create `.clang-format` (15 min); run `clang-format -i` over existing code; commit "format: apply baseline"
3. Create `.gitignore` per [ADR-0011 §7](docs/adr/0011-phase-0-setup.md) (10 min)
4. Create `cmake/tidy/aggressive.tidy`, `cmake/tidy/balanced.tidy`; copy aggressive → committed `.clang-tidy`; add CMake `configure_file` switch (45 min)
5. Refactor `CMakeLists.txt` per [ADR-0011 §4](docs/adr/0011-phase-0-setup.md) (60 min); add `cmake/struct-align-config.cmake.in` and `cmake/FindLibClang.cmake`
6. Create `cmake/toolchain/Emscripten.cmake` with `EMSCRIPTEN_VERSION = 3.1.74` ([ADR-0001](docs/adr/0001-wasm-integration.md)) (15 min)
7. Create `.github/workflows/ci.yml` — 7 jobs per [ADR-0011 §3](docs/adr/0011-phase-0-setup.md) (90 min)
8. Author `README.md` per [ADR-0011 §5](docs/adr/0011-phase-0-setup.md) — must include "Why struct padding matters" section (60 min)
9. Verify fresh-clone build on Linux + macOS + Windows (30 min)

### Phase 1 — Core polish (~2 days) — [ADR-0002](docs/adr/0002-file-structure.md), [ADR-0006](docs/adr/0006-logging.md), [ADR-0007](docs/adr/0007-error-handling.md), [ADR-0013](docs/adr/0013-platform-test-coverage.md)

1. Migrate file layout per ADR-0002: `src/core/`, `src/parser/`, `src/cli/`, `src/wasm/`. **Delete** root-level `main.cpp` (do not migrate the old code).
2. Translate Bulgarian comments in `src/` to English (`grep -rEn '[А-я]' src/ test/` finds them) per [ADR-0009](docs/adr/0009-i18n.md)
3. Author `src/core/portability.hpp` with `STRUCT_ALIGN_UNREACHABLE` per [ADR-0007 §"Portable utilities"](docs/adr/0007-error-handling.md)
4. Refactor `getTypeInfo` per ADR-0007 — replace `throw` with `assert(false); STRUCT_ALIGN_UNREACHABLE();`
5. Extend `OptimizationResult` (and any other result types) with `warnings[]` and `errors[]` per ADR-0007
6. Implement `Logger` interface in `src/core/log.hpp` per ADR-0006 (callback-based, compile-time gated, lazy formatting)
7. Refactor existing tests to `TEST_P` parameterization per ADR-0013; add Category B (9 tests) and Category C (2 tests) for platform-divergent types
8. Author `test/core/test_helpers.hpp` (`makeField`, `expectedFor`) per ADR-0013

### Phase 2 — CLI + lightweight parser (~5 days) — [ADR-0003](docs/adr/0003-json-schema.md), [ADR-0005](docs/adr/0005-custom-types-strategy.md), [ADR-0008](docs/adr/0008-configuration.md), [ADR-0010](docs/adr/0010-parser-spec.md)

1. Author `docs/schema/struct-align.schema.json` per ADR-0003 — JSON Schema Draft 2020-12, full diagnostic-code list
2. Author `docs/schema/struct-align.config.schema.json` per ADR-0008
3. Implement `src/core/diagnostic.hpp`, `src/core/analysis_result.hpp`, `src/core/config.hpp`
4. Implement `loadConfig` (5-level cascade) per ADR-0008
5. Implement Stage 1 of parser (lexical preprocessing) per ADR-0010 — fixture tests per matrix row
6. Implement Stage 2 (scope discovery + typedef pre-pass) — fixture tests
7. Implement Stage 3 (field classification, declarator parser, virtual detection) — fixture tests
8. Implement Stage 4 (TypeResolver — 8-step ladder) per ADR-0005
9. Implement `src/core/stdlib_types.hpp` — heuristic table with libstdc++/libc++/MSVC/x86_32 columns
10. Implement `src/core/reporter.hpp` — text + JSON output, hand-rolled serializer (no external lib in core)
11. Implement `src/cli/main.cpp` — argument parsing → effective Config → analyze → emit; exit codes per ADR-0003
12. Author parser fixtures under `test/fixtures/parser/<case>/{input.hpp,expected.json}` per [ADR-0010 §"Test fixture format"](docs/adr/0010-parser-spec.md) — minimum one fixture per decision-matrix row
13. Author `test/bench/` benchmark per [ADR-0010 performance budgets](docs/adr/0010-parser-spec.md) (parse ≤ 5 ms/KB; end-to-end ≤ 20 ms/5 KB)
14. CI green on all 7 jobs

### Phase 3 — VSCode extension Variant A (~5 days) — [ADR-0001](docs/adr/0001-wasm-integration.md), [ADR-0008](docs/adr/0008-configuration.md)

**Scaffold complete (initial commit):**
1. ✅ `extension/` TypeScript scaffold — `package.json`, `tsconfig.json`, `.vscodeignore`, `README.md`
2. ✅ embind bindings — `src/wasm/bindings.cpp` exposes `analyzeSource(source, platform, stdlib, filename, threshold)` returning the JSON schema
3. ✅ WASM CMake — `src/wasm/CMakeLists.txt` with Emscripten settings per [ADR-0001](docs/adr/0001-wasm-integration.md) (`MODULARIZE=1`, `EXPORT_ES6=1`, `-Oz`, embind, exceptions)
4. ✅ Extension entry — `extension/src/extension.ts` activates on `cpp`/`c` files, debounced on-edit analysis
5. ✅ `Analyzer` — `extension/src/analyzer.ts` lazy-loads WASM module via dynamic import
6. ✅ `DiagnosticProvider` — `extension/src/diagnostic-provider.ts` surfaces optimization hints + analyzer warnings
7. ✅ Settings — `structAlign.platform`, `stdlibImpl`, `variant`, `paddingThreshold`, `enableRealTime`
8. ✅ CI integration — `ts-build` job in `.github/workflows/ci.yml`

**Remaining for v1.0:**
- Actually build the WASM module with Emscripten 3.1.74 (CI does this)
- Copy WASM artefacts to `extension/wasm/` (script or CI step)
- CodeActionProvider for Quick Fix (apply suggested reorder)
- HoverProvider (visualize layout on hover)
- Test in VSCode dev host with real C/C++ files
- Verify WASM size budget ≤ 500 KB gzipped (gated in CI)
- Schema validation in dev builds (embed `docs/schema/struct-align.schema.json` at bundle time)

### Phase 4 — Variant B (libclang) — [ADR-0004](docs/adr/0004-libclang-variant-b.md), [ADR-0012](docs/adr/0012-feature-roadmap.md)

**Phase 4.0 (1–2-day spike)** is mandatory before any Phase 4 commitment.
Then phases 4.1 → 4.6 per ADR-0004. Three-OS coverage from day one.

### Phase 5 — Publish — TBD post-MVP

---

## ADR map — phase → applicable ADRs

| Phase | Primary ADRs | Secondary |
|---|---|---|
| 0 — Setup | [0011](docs/adr/0011-phase-0-setup.md) | [0009](docs/adr/0009-i18n.md), [0001](docs/adr/0001-wasm-integration.md) |
| 1 — Core polish | [0002](docs/adr/0002-file-structure.md), [0006](docs/adr/0006-logging.md), [0007](docs/adr/0007-error-handling.md), [0013](docs/adr/0013-platform-test-coverage.md) | [0009](docs/adr/0009-i18n.md) |
| 2 — CLI + parser | [0003](docs/adr/0003-json-schema.md), [0005](docs/adr/0005-custom-types-strategy.md), [0008](docs/adr/0008-configuration.md), [0010](docs/adr/0010-parser-spec.md) | [0007](docs/adr/0007-error-handling.md) |
| 3 — Extension Variant A | [0001](docs/adr/0001-wasm-integration.md), [0008](docs/adr/0008-configuration.md) | [0003](docs/adr/0003-json-schema.md) |
| 4 — Variant B | [0004](docs/adr/0004-libclang-variant-b.md), [0012](docs/adr/0012-feature-roadmap.md) | [0008](docs/adr/0008-configuration.md) |
| Cross-cutting (always) | [0006](docs/adr/0006-logging.md), [0007](docs/adr/0007-error-handling.md), [0009](docs/adr/0009-i18n.md), [0012](docs/adr/0012-feature-roadmap.md) | — |

---

## Definition of done — v1.0

- ✅ All 7 CI jobs green; the three native jobs (`native-linux`, `native-mac`, `native-windows`) validate Linux + macOS + Windows builds + tests + Variant B; the other four (`wasm-build`, `format-check`, `tidy-check`, `schema-validation`) are Ubuntu-only by design
- ✅ WASM size ≤ 500 KB gzipped (`.wasm` + `struct_align.js`)
- ✅ Every row in the [ADR-0010 decision matrix](docs/adr/0010-parser-spec.md) has at least one passing fixture test
- ✅ Three-platform parameterized tests (Categories A + B + C per [ADR-0013](docs/adr/0013-platform-test-coverage.md)) pass on all native runners
- ✅ End-to-end performance benchmark ≤ 20 ms for a 5 KB representative source
- ✅ VSCode extension installs locally, analyzes a sample file, surfaces a Quick Fix
- ✅ The README's "Why struct padding matters" example reproduces in the tool
- ✅ JSON output validates against `docs/schema/struct-align.schema.json` for every fixture

---

## Pre-flight checklist — before you write code

- [ ] Read this document end to end
- [ ] Skim every ADR title in [docs/adr/README.md](docs/adr/README.md)
- [ ] Read [ADR-0011](docs/adr/0011-phase-0-setup.md) cover to cover
- [ ] Read [ADR-0010](docs/adr/0010-parser-spec.md) cover to cover
- [ ] Confirm dev environment: gcc-12+ or clang-15+ or MSVC 19.34+, CMake 3.20+, git
- [ ] Run existing tests once to confirm current baseline: `cmake -S . -B build && cmake --build build && ctest --test-dir build`
- [ ] Have access to all three OSes for end-of-Phase-0 verification

---

## When you hit something not covered

If a real implementation question is not covered by an ADR or this handoff:

1. **Don't guess.** Ask the Architect.
2. The answer becomes a new ADR. Next available slot is **ADR-0014** per [ADR-0012 reservations](docs/adr/0012-feature-roadmap.md).
3. Don't ship an undocumented decision — every load-bearing choice that future contributors will rely on belongs in an ADR.

---

## Open questions

**None.** All thirteen ADRs are Accepted, Reviewer round 1 + round 2 verified.

---

*Architect handoff complete. Build with confidence.*
