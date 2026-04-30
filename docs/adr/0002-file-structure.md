# ADR-0002: Source tree layout and module boundaries

**Status:** Accepted
**Date:** 2026-04-30
**Decision-maker:** Architect (with project owner)

## Context

Current source layout is flat (`src/types.hpp`, `src/layout_engine.hpp`, …). [TASK_4.md](../../TASK_4.md) anticipates `src/core/` and `src/parser/`. Mismatch between plan and reality must be resolved before Phase 2 begins.

The project will eventually contain **three deliverables** in the same repo:
1. C++ core library (header-only)
2. CLI binary (`struct-align`)
3. WASM module (consumed by VSCode extension)
4. VSCode extension (TypeScript)

## Decision

Adopt the following layout, organized by **deliverable** at the top level and by **module** below it.

```
vscode-aligned-extension/
├── src/                          # C++ source
│   ├── core/                     # platform-independent analysis library (header-only)
│   │   ├── types.hpp
│   │   ├── layout_engine.hpp
│   │   ├── optimizer.hpp
│   │   └── reporter.hpp
│   ├── parser/                   # source-to-FieldInfo extractors
│   │   ├── lightweight_parser.hpp   # Variant A (regex/string-based)
│   │   └── libclang_parser.hpp      # Variant B (Phase 4) — header + .cpp
│   ├── cli/                      # CLI entry point
│   │   └── main.cpp
│   └── wasm/                     # WASM bindings
│       └── bindings.cpp          # embind exports
│
├── extension/                    # VSCode extension (TypeScript) — Phase 3+
│   ├── src/
│   ├── package.json
│   └── tsconfig.json
│
├── test/
│   ├── core/
│   │   ├── test_layout.cpp
│   │   └── test_optimizer.cpp
│   ├── parser/
│   │   └── test_lightweight_parser.cpp
│   └── integration/
│       └── test_pipeline.cpp     # parser → optimizer → reporter
│
├── docs/
│   ├── adr/
│   └── schema/                   # JSON Schema files (ADR-0003)
│
├── cmake/                        # CMake helpers (toolchain files, etc.)
│
├── CMakeLists.txt
├── PROJECT_PLAN.md
├── README.md                     # (to be created)
└── LICENSE
```

### Include style

Prefix-qualified includes:

```cpp
#include "core/types.hpp"
#include "core/layout_engine.hpp"
#include "parser/lightweight_parser.hpp"
```

Rationale: clearer intent, no ambiguity if two modules ever have files with the same name, easier to grep for module-level dependencies.

### CMake changes

```cmake
# After migration:
target_include_directories(struct-align-cli PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_include_directories(layout_tests   PRIVATE ${CMAKE_SOURCE_DIR}/src)
```

Tests no longer need `${CMAKE_SOURCE_DIR}` for root — only `src/`.

### Migration steps for the Developer

1. Create the directory tree: `src/core/`, `src/parser/`, `src/cli/`, `src/wasm/`, `test/core/`, `test/parser/`, `test/integration/`.
2. Move existing files using `git mv` (preserves history):
   - `src/types.hpp` → `src/core/types.hpp`
   - `src/layout_engine.hpp` → `src/core/layout_engine.hpp`
   - `src/optimizer.hpp` → `src/core/optimizer.hpp`
   - `src/reporter.hpp` → `src/core/reporter.hpp` (currently empty — keep stub)
   - `src/lightweight_parser.hpp` → `src/parser/lightweight_parser.hpp`
   - `test/test_layout.cpp` → `test/core/test_layout.cpp`
3. Update all `#include` statements to use prefix paths.
4. **Delete root-level `main.cpp`.** The existing file is a sanity-check script — not the real CLI entry point. The new `src/cli/main.cpp` is written from scratch per [TASK_4.md](../../TASK_4.md) and the JSON output shape from [ADR-0003](0003-json-schema.md). Do not migrate the old code.
5. Update [CMakeLists.txt](../../CMakeLists.txt):
   - Replace `add_executable(vscode-alignment-extension main.cpp)` with the new CLI target sourced from `src/cli/main.cpp`.
   - Adjust `target_include_directories` to point at `src/`.
   - Update `add_executable(layout_tests test/test_layout.cpp)` to `test/core/test_layout.cpp`.
6. Run `cmake --build build && ctest` — must pass before commit.

### Naming conventions

- **Files:** `snake_case.hpp` / `snake_case.cpp` (already in use).
- **Types:** `PascalCase` (already in use).
- **Functions / variables:** `camelCase` for free functions (`computeLayout`, `optimizeLayout`), `snake_case` for struct fields (`total_size`, `padding_before`) — matches existing code.
- **Macros:** `UPPER_SNAKE_CASE` (only for header guards; prefer `#pragma once` going forward).

### Header guards

Existing files use `#ifndef`/`#define`. **Migrate to `#pragma once`** during the move — supported by all target compilers (gcc, clang, MSVC). Less boilerplate, fewer typos.

## Consequences

- All future code goes into the appropriate module — no top-level files in `src/`.
- Tests mirror the source tree — easy to find the test for a given module.
- The extension's TypeScript code lives in its own subtree, fully independent build.
- WASM bindings are isolated in `src/wasm/` so the core stays free of Emscripten-specific includes.

## References
- [TASK_4.md](../../TASK_4.md) — original layout sketch
- [CMakeLists.txt](../../CMakeLists.txt)
