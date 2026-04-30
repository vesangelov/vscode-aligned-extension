# ADR-0011: Phase 0 setup — code style, linting, CI, build infrastructure

**Status:** Accepted
**Date:** 2026-04-30
**Decision-maker:** Architect (with project owner)

## Context

Before any meaningful implementation begins on Phase 2 ([CLI](../../TASK_4.md)) or beyond, the project needs reproducible-build infrastructure: code style enforcement, static analysis, multi-platform CI, install rules, README, and miscellaneous editor/git configuration. Without it:
- PRs argue over formatting instead of substance.
- Bugs that CI would catch slip in.
- New contributors can't build the project on their machine.

This ADR is the one-stop spec for everything in Phase 0. The Developer creates the actual files; the Architect specifies their content.

## Decision

Establish the following Phase 0 baseline:

1. **Code style** — `.clang-format` derived from Microsoft, Allman braces, 100-col, 4-space indent.
2. **Static analysis** — two `.clang-tidy` profiles (Aggressive default, Balanced opt-in) selected via a CMake option.
3. **CI** — 7 GitHub Actions jobs covering native (Linux/macOS/Windows), WASM size gate, format check, lint, schema validation.
4. **CMake** — modular options, find-libclang per-OS, install rules, package config for downstream consumption.
5. **README** — full outline including a "Why struct padding matters" educational section.
6. **`.editorconfig`** — consistent indentation across editors.
7. **`.gitignore`** — covers all generated artefacts.

## 1. Code style — `.clang-format`

File: `.clang-format` at repo root.

```yaml
---
Language: Cpp
BasedOnStyle: Microsoft

# Indentation
IndentWidth: 4
TabWidth: 4
UseTab: Never
ContinuationIndentWidth: 4
NamespaceIndentation: None
AccessModifierOffset: -4

# Line length
ColumnLimit: 100

# Braces (Allman)
BreakBeforeBraces: Allman
Cpp11BracedListStyle: false

# Pointers / references
PointerAlignment: Left           # int* x  (not int *x)
ReferenceAlignment: Pointer      # follow PointerAlignment

# Includes
SortIncludes: CaseInsensitive
IncludeBlocks: Regroup
IncludeCategories:
  - Regex: '^"core/'
    Priority: 1
  - Regex: '^"parser/'
    Priority: 2
  - Regex: '^"cli/'
    Priority: 3
  - Regex: '^"wasm/'
    Priority: 4
  - Regex: '^<.*\.hpp>'
    Priority: 5
  - Regex: '^<.*>'
    Priority: 6

# Functions
AllowShortFunctionsOnASingleLine: Empty
AllowShortIfStatementsOnASingleLine: Never
AllowShortLoopsOnASingleLine: false
AllowShortLambdasOnASingleLine: All
AlwaysBreakTemplateDeclarations: Yes

# Spacing
SpaceAfterTemplateKeyword: true
SpaceBeforeParens: ControlStatements
SpaceBeforeRangeBasedForLoopColon: true
SpacesInAngles: Never
SpacesInParentheses: false

# Wrapping
BinPackArguments: false
BinPackParameters: false
AlignAfterOpenBracket: Align

# Misc
FixNamespaceComments: true
ReflowComments: true
```

Apply across all `.hpp` / `.cpp` files in `src/` and `test/`. Format-check job in CI fails on any deviation.

## 2. Static analysis — `.clang-tidy` (two profiles)

### Layout

```
cmake/tidy/aggressive.tidy        (full strict — default)
cmake/tidy/balanced.tidy          (curated subset — opt-in)
.clang-tidy                       (active config; populated at CMake configure time)
```

### Aggressive profile (default)

```yaml
---
Checks: >
  -*,
  bugprone-*,
  cert-*,
  clang-analyzer-*,
  concurrency-*,
  cppcoreguidelines-*,
  hicpp-*,
  misc-*,
  modernize-*,
  performance-*,
  portability-*,
  readability-*,
  -modernize-use-trailing-return-type,
  -readability-magic-numbers,
  -readability-identifier-length,
  -cppcoreguidelines-avoid-magic-numbers,
  -hicpp-avoid-c-arrays,
  -modernize-avoid-c-arrays,
  -cppcoreguidelines-avoid-c-arrays,
  -cppcoreguidelines-pro-bounds-constant-array-index,
  -cppcoreguidelines-pro-bounds-pointer-arithmetic
WarningsAsErrors: '*'
HeaderFilterRegex: 'src/(core|parser|cli|wasm)/.*\.hpp$'
FormatStyle: file
```

The disabled checks are exclusions necessary for layout/parser code that legitimately works with byte arrays, integer constants for sizes, and array-to-pointer decay. Per-line escapes (`// NOLINT(...)`) are allowed for genuine exceptions; not-allowed for "I disagree."

### Balanced profile (opt-in)

```yaml
---
Checks: >
  -*,
  bugprone-*,
  performance-*,
  modernize-*,
  readability-*,
  cppcoreguidelines-pro-*,
  -modernize-use-trailing-return-type,
  -readability-magic-numbers,
  -readability-identifier-length,
  -cppcoreguidelines-pro-bounds-constant-array-index,
  -cppcoreguidelines-pro-bounds-pointer-arithmetic
WarningsAsErrors: '*'
HeaderFilterRegex: 'src/(core|parser|cli|wasm)/.*\.hpp$'
FormatStyle: file
```

### Switching mechanism

CMake option:

```cmake
set(STRUCT_ALIGN_TIDY_PROFILE "aggressive"
    CACHE STRING "clang-tidy profile: aggressive | balanced")
set_property(CACHE STRUCT_ALIGN_TIDY_PROFILE
    PROPERTY STRINGS "aggressive" "balanced")

configure_file(
    "${CMAKE_SOURCE_DIR}/cmake/tidy/${STRUCT_ALIGN_TIDY_PROFILE}.tidy"
    "${CMAKE_SOURCE_DIR}/.clang-tidy"
    COPYONLY)
```

Default behavior: aggressive. To switch:
```bash
cmake -B build -DSTRUCT_ALIGN_TIDY_PROFILE=balanced
```

A default `.clang-tidy` (a copy of `cmake/tidy/aggressive.tidy`) is **committed at the repo root** so fresh clones have linter config available before any CMake configure runs. IDE tooling (clangd, VSCode C++ extension) reads `.clang-tidy` directly and therefore works on a fresh checkout.

CMake's `configure_file(... COPYONLY)` overwrites `.clang-tidy` on every configure, syncing it with `STRUCT_ALIGN_TIDY_PROFILE`. The committed copy is the canonical aggressive profile; a CI sanity-check job (`tidy-default-sync`) verifies it stays byte-identical to `cmake/tidy/aggressive.tidy` so the committed default never drifts.

### CI policy

CI **always** runs the aggressive profile, regardless of any local CMake configuration. The balanced profile is for developer ergonomics during exploration / refactor — never a way to bypass quality gates.

## 3. CI pipeline — GitHub Actions

File: `.github/workflows/ci.yml`

### Triggers

```yaml
on:
  push:
    branches: [main]
  pull_request:
  schedule:
    - cron: '0 4 * * *'   # Daily 04:00 UTC — catches dependency rot
```

### Jobs (7 total)

| # | Job | Runner | Responsibility |
|---|---|---|---|
| 1 | `native-linux` | `ubuntu-22.04` | Build with both gcc-12 and clang-15 (matrix); run all tests including Variant B (`BUILD_LIBCLANG_PARSER=ON`); run on three platform targets via test parameterization |
| 2 | `native-mac` | `macos-14` | Apple clang; full build + tests + Variant B (Xcode CLT bundled libclang) |
| 3 | `native-windows` | `windows-2022` | MSVC; full build + tests + Variant B (`choco install llvm` provides libclang) |
| 4 | `wasm-build` | `ubuntu-22.04` | Emscripten build of WASM module; **size gate**: gzipped `.wasm` + JS glue ≤ 500 KB ([ADR-0001](0001-wasm-integration.md)); fail on regression > 10% versus `main` baseline |
| 5 | `format-check` | `ubuntu-latest` | `clang-format --dry-run -Werror` against `src/`, `test/`; fails on any diff |
| 6 | `tidy-check` | `ubuntu-22.04` | `clang-tidy` with aggressive profile; HeaderFilter as in `.clang-tidy`; emit GitHub annotations; fail on any warning |
| 7 | `schema-validation` | `ubuntu-latest` | Build CLI; run on fixture inputs; validate JSON output with `ajv-cli` against `docs/schema/struct-align.schema.json`; ensures [ADR-0003](0003-json-schema.md) compliance |

### Caching

| Cache | Why |
|---|---|
| `~/.emsdk` | Emscripten SDK download is multi-minute |
| `${{ runner.tool_cache }}/llvm` | Windows libclang via choco is slow |
| `~/.ccache` | Speeds up native rebuilds significantly |
| `node_modules` (when `extension/` arrives) | Standard |

### Failure policy

- All 7 jobs are required for merge into `main`.
- Daily scheduled run posts to a (yet-to-create) `#struct-align-ci` channel on failure — alerts to dependency rot before the next PR notices.

### Status badges in README

```markdown
![CI](https://github.com/<org>/<repo>/actions/workflows/ci.yml/badge.svg)
```

## 4. CMake additions

Replace [CMakeLists.txt](../../CMakeLists.txt) with a structure supporting modular builds, install, and downstream consumption.

### Top-level structure

```cmake
cmake_minimum_required(VERSION 3.20)
project(struct-align VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ─── Options ────────────────────────────────────────────────────────────────
option(BUILD_TESTS              "Build test suite"                   ON)
option(BUILD_CLI                "Build CLI binary"                   ON)
option(BUILD_WASM               "Build WASM module (Emscripten)"     OFF)
option(BUILD_LIBCLANG_PARSER    "Build Variant B (libclang)"         OFF)
option(STRUCT_ALIGN_DEV         "Enable dev-only checks/asserts"     OFF)

set(STRUCT_ALIGN_TIDY_PROFILE "aggressive"
    CACHE STRING "clang-tidy profile: aggressive | balanced")
set_property(CACHE STRUCT_ALIGN_TIDY_PROFILE
    PROPERTY STRINGS "aggressive" "balanced")

# ─── Tooling configuration ──────────────────────────────────────────────────
configure_file(
    "${CMAKE_SOURCE_DIR}/cmake/tidy/${STRUCT_ALIGN_TIDY_PROFILE}.tidy"
    "${CMAKE_SOURCE_DIR}/.clang-tidy" COPYONLY)

# Always emit compile_commands.json — needed by libclang parser AND by IDE tooling
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ─── Core (header-only INTERFACE library) ───────────────────────────────────
add_library(struct-align-core INTERFACE)
target_include_directories(struct-align-core INTERFACE
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/src>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/struct-align>)
target_compile_features(struct-align-core INTERFACE cxx_std_20)

# ─── Subdirectories ─────────────────────────────────────────────────────────
if(BUILD_LIBCLANG_PARSER)
    add_subdirectory(src/parser/libclang)   # produces struct-align-libclang lib
endif()

if(BUILD_CLI AND NOT EMSCRIPTEN)
    add_subdirectory(src/cli)
endif()

if(BUILD_WASM AND EMSCRIPTEN)
    add_subdirectory(src/wasm)
endif()

if(BUILD_TESTS)
    enable_testing()
    add_subdirectory(test)
endif()

# ─── Install & package config ───────────────────────────────────────────────
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

install(DIRECTORY src/core/ src/parser/
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/struct-align
        FILES_MATCHING PATTERN "*.hpp")

install(TARGETS struct-align-core
        EXPORT struct-align-targets
        INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

if(BUILD_CLI AND NOT EMSCRIPTEN)
    install(TARGETS struct-align-cli
            RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

install(FILES
        docs/schema/struct-align.schema.json
        docs/schema/struct-align.config.schema.json
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/struct-align/schema)

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/struct-align-config-version.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion)

configure_package_config_file(
    cmake/struct-align-config.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/struct-align-config.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/struct-align)

install(EXPORT struct-align-targets
        FILE struct-align-targets.cmake
        NAMESPACE struct-align::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/struct-align)

install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/struct-align-config.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/struct-align-config-version.cmake"
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/struct-align)
```

### libclang find logic (per ADR-0004)

In `src/parser/libclang/CMakeLists.txt`:

```cmake
# Try standard find_package first
find_package(Clang QUIET CONFIG)

if(NOT Clang_FOUND)
    # Fall back to manual search per ADR-0004 platform paths
    include(${CMAKE_SOURCE_DIR}/cmake/FindLibClang.cmake)
endif()

if(NOT LIBCLANG_LIBRARY)
    message(FATAL_ERROR
        "libclang not found. See ADR-0004 for installation per OS:\n"
        "  Linux:   apt install libclang-dev / dnf install clang-devel\n"
        "  macOS:   xcode-select --install  or  brew install llvm\n"
        "  Windows: winget install LLVM.LLVM\n"
        "Or set -DLIBCLANG_PATH=<path-to-libclang>")
endif()

add_library(struct-align-libclang STATIC libclang_parser.cpp)
target_link_libraries(struct-align-libclang PUBLIC struct-align-core PRIVATE ${LIBCLANG_LIBRARY})
target_include_directories(struct-align-libclang PRIVATE ${LIBCLANG_INCLUDE_DIRS})
```

`cmake/FindLibClang.cmake` implements the per-OS search paths from [ADR-0004](0004-libclang-variant-b.md).

### Downstream usage

After install, downstream CMake projects:

```cmake
find_package(struct-align 1.0 REQUIRED)
target_link_libraries(my-tool PRIVATE struct-align::struct-align-core)
```

## 5. README structure

File: `README.md` at repo root. Authored in English ([ADR-0009](0009-i18n.md)). Outline:

```markdown
# struct-align

> Find and fix wasted space in your C/C++ structs.

[![CI](badge)](link) [![License](badge)](LICENSE) [![VS Code](badge)](marketplace)

---

## Why struct padding matters

C and C++ lay out struct fields **in declaration order**. Each field must
sit at an offset that is a multiple of its alignment. When the next field
needs more alignment than the running offset provides, the compiler
inserts **padding bytes** — silent, invisible, and free in CPU terms but
costly in memory.

Consider this struct:

```cpp
struct Order {
    char     order_type;   // 1 byte
    double   price;        // 8 bytes
    uint32_t quantity;     // 4 bytes
    uint64_t order_id;     // 8 bytes
};
```

It looks like 21 bytes of data. The compiler actually allocates **32 bytes**
— eleven bytes are padding the developer never wrote. Reorder it by
alignment (largest first) and the same data fits in **24 bytes**:

```cpp
struct Order {
    double   price;
    uint64_t order_id;
    uint32_t quantity;
    char     order_type;
};
```

That's 25% less memory, with identical functionality. For systems
processing millions of records — fintech order books, game ECS
components, network packet buffers — this compounds into significant
gains in cache efficiency, bandwidth, and cost.

`struct-align` finds these wasted bytes automatically.

## What it does

- Analyzes C/C++ struct and class definitions
- Reports current layout, padding, and total size per platform
- Suggests an optimal field reordering
- Surfaces results inline in VSCode or as JSON for CI/CD

[screenshot or animated GIF of the VSCode extension]

## Quickstart — CLI

```bash
# Install
brew install struct-align            # macOS
apt install struct-align             # Debian/Ubuntu  (when published)
winget install struct-align          # Windows        (when published)

# Or build from source — see below

# Use
struct-align my_header.hpp
struct-align my_header.hpp --json --platform=x86_64-linux
```

## VSCode extension

Search "struct-align" in the Extensions marketplace, or install via:

```
ext install struct-align.struct-align
```

[settings screenshot]

## Configuration

`struct-align` reads configuration from CLI flags, environment, a
project file, and a user-global file — in that precedence order. See
[ADR-0008](docs/adr/0008-configuration.md) for the full model.

Common settings:
- `--platform=x86_64-linux | x86_64-windows | x86_32`
- `--variant=lightweight | libclang`
- `--json` — machine-readable output

## Build from source

Requirements:
- C++20 compiler (gcc-12+, clang-15+, MSVC 19.34+)
- CMake 3.20+
- Optional: libclang for Variant B
- Optional: Emscripten 3.1.x for WASM

```bash
git clone <repo>
cd struct-align
cmake -S . -B build -DBUILD_TESTS=ON
cmake --build build
ctest --test-dir build
sudo cmake --install build
```

For the WASM build (used by the VSCode extension):
```bash
emcmake cmake -S . -B build-wasm -DBUILD_WASM=ON -DBUILD_CLI=OFF -DBUILD_TESTS=OFF
emmake cmake --build build-wasm
```

For Variant B (libclang-based deep analysis):
```bash
cmake -S . -B build -DBUILD_LIBCLANG_PARSER=ON
```

## How it works

Architecture and design decisions are recorded as ADRs in
[docs/adr/](docs/adr/). Start with the index — each ADR is small, focused,
and explains a single decision.

## Project structure

```
src/
  core/         platform-independent analysis library
  parser/       lightweight + libclang parsers
  cli/          command-line frontend
  wasm/         Emscripten bindings
extension/      VSCode extension (TypeScript)
test/           unit + integration tests + fixtures
docs/adr/       architecture decision records
docs/schema/    JSON schemas for output and configuration
```

## Contributing

1. Open an issue for any non-trivial change before sending a PR.
2. Run `cmake --build build && ctest --test-dir build` locally.
3. Run `clang-format -i` on changed files.
4. CI must be green.

## License

[MIT — see LICENSE](LICENSE)
```

The "Why struct padding matters" section is **mandatory**. It is the most-cited part of the README in marketplace listings and search results.

## 6. `.editorconfig`

File: `.editorconfig` at repo root.

```ini
root = true

[*]
end_of_line = lf
insert_final_newline = true
charset = utf-8
indent_style = space
trim_trailing_whitespace = true

[*.{cpp,hpp,h,c,cc}]
indent_size = 4

[CMakeLists.txt]
indent_size = 4

[*.cmake]
indent_size = 4

[*.{ts,tsx,js,jsx,json,yml,yaml}]
indent_size = 2

[*.md]
trim_trailing_whitespace = false
indent_size = 2

[Makefile]
indent_style = tab
```

## 7. `.gitignore`

The user has confirmed `comments.txt` is personal — it stays gitignored. Required entries:

```gitignore
# Build outputs
build/
build-*/
out/
dist/

# Note: `.clang-tidy` IS committed (a copy of cmake/tidy/aggressive.tidy).
#       CMake regenerates it on configure to honor STRUCT_ALIGN_TIDY_PROFILE,
#       but the committed default makes fresh clones IDE-ready before cmake.
#       A CI job (tidy-default-sync) verifies it stays in sync with the source.

# CMake
CMakeCache.txt
CMakeFiles/
cmake_install.cmake
compile_commands.json
CTestTestfile.cmake
Testing/

# Object files / binaries
*.o
*.obj
*.a
*.lib
*.so
*.dylib
*.dll
*.exe

# WASM artefacts
*.wasm
*.wasm.map

# Editor / IDE
.vscode/settings.json
.vscode/.ropeproject
.idea/
*.swp
*.swo
.DS_Store

# Note: .vscode/launch.json and .vscode/tasks.json ARE committed
#       so contributors get a working debugger / build setup

# Node (for extension/)
node_modules/
*.tsbuildinfo
extension/dist/
extension/*.vsix

# Coverage / profiling
*.gcov
*.gcda
*.gcno
coverage/
*.profraw
*.profdata

# Personal scratch
comments.txt
*.local.md
```

`.clang-tidy` is **committed** (a copy of `cmake/tidy/aggressive.tidy`) so fresh clones have IDE linter config before any CMake configure. CMake regenerates it on configure to honor `STRUCT_ALIGN_TIDY_PROFILE`. The two profile sources (`cmake/tidy/aggressive.tidy`, `cmake/tidy/balanced.tidy`) are committed; a `tidy-default-sync` CI job verifies the committed `.clang-tidy` matches the aggressive source.

## Implementation order for the Developer

Phase 0 is sequenced so each step unblocks the next:

1. **`.editorconfig`** (5 min) — establishes baseline before any code change.
2. **`.clang-format`** (15 min) — write file; `clang-format -i` over existing code; commit "format: apply baseline style". This is the migration; subsequent commits won't churn.
3. **`.gitignore`** (10 min) — full content per Section 7. Verify `build/` etc. don't leak into git.
4. **`.clang-tidy` profiles + CMake switch** (30 min) — `cmake/tidy/aggressive.tidy`, `cmake/tidy/balanced.tidy`, the `configure_file` rule. Run aggressive once over existing code; expect findings; fix or NOLINT-justify each.
5. **CMake refactor** (60 min) — refactor [CMakeLists.txt](../../CMakeLists.txt) per Section 4. Verify all builds: `BUILD_TESTS=ON`, `BUILD_CLI=ON`, `BUILD_LIBCLANG_PARSER=OFF` (for now — Variant B is Phase 4). Add `cmake/struct-align-config.cmake.in`.
6. **CI workflow** (60 min) — `.github/workflows/ci.yml` with all 7 jobs per Section 3. Test locally with `act` if possible. Iterate until all jobs green on a sample PR.
7. **README** (60 min) — full content per Section 5. The "Why struct padding matters" section is the hardest — write clearly and use the example from the existing project.
8. **Verify end-to-end** — fresh clone + cmake configure + build + test on each of the three host OSes.

Total: roughly one focused day. Do not skip steps; each is small but each removes a future source of bugs.

## Consequences

- **First PR after Phase 0 is large** (style migration touches every file). This is unavoidable and should be a single "format: apply baseline" commit, easily reviewable.
- **Aggressive linter will surface real issues** in existing code. Fix root cause where possible; per-line NOLINT with justification comment otherwise. Document patterns of legitimate exceptions in `cmake/tidy/aggressive.tidy` as new exclusions if a class of false positives emerges across many files.
- **`comments.txt` and any future personal scratch** stays gitignored — agreed convention.
- **Three-OS CI from day one** matches the [ADR-0004](0004-libclang-variant-b.md) commitment to first-class Windows support — no "we'll fix Windows later" surprises.
- **Modular CMake options** mean a contributor working only on the parser doesn't need to install Emscripten or libclang.
- **Install + package config** means the C++ core is ready to be a real library if any downstream tool ever wants it (CI integrations, IDE plugins beyond VSCode).

## What this does NOT cover

- **Release process / versioning automation** — semantic-release, changesets, etc. Defer until first 1.0 release approaches.
- **Dependabot / Renovate** for dependency updates — useful when there are dependencies; revisit when `extension/` arrives with `package.json`.
- **Code coverage gating** — gcov/lcov or LLVM's source-based coverage. Useful but not blocking; revisit after first real test suite is written.
- **Pre-commit hooks** — could mirror format-check / tidy-check locally. Defer; CI catches everything anyway.

## References
- [ADR-0001](0001-wasm-integration.md) — WASM size budget enforced in CI
- [ADR-0002](0002-file-structure.md) — directory layout reflected in install rules
- [ADR-0003](0003-json-schema.md) — schema validated by `schema-validation` job
- [ADR-0004](0004-libclang-variant-b.md) — libclang find logic and CI matrix
- [ADR-0009](0009-i18n.md) — README in English
