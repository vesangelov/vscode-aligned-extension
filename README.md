# struct-align

> Find and fix wasted space in your C/C++ structs.

<!-- Badges go here once the repo is public:
[![CI](https://github.com/<org>/struct-align/actions/workflows/ci.yml/badge.svg)](https://github.com/<org>/struct-align/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)
-->

---

## Why struct padding matters

C and C++ lay out struct fields **in declaration order**. Each field must sit at an offset that is a multiple of its alignment. When the next field needs more alignment than the running offset provides, the compiler inserts **padding bytes** — silent, invisible, and free in CPU terms but costly in memory.

Consider this struct:

```cpp
struct Order {
    char     order_type;   // 1 byte
    double   price;        // 8 bytes
    uint32_t quantity;     // 4 bytes
    uint64_t order_id;     // 8 bytes
};
```

It looks like 21 bytes of data. The compiler actually allocates **32 bytes** — eleven bytes are padding the developer never wrote. Reorder by alignment (largest first) and the same data fits in **24 bytes**:

```cpp
struct Order {
    double   price;
    uint64_t order_id;
    uint32_t quantity;
    char     order_type;
};
```

That's 25% less memory, with identical functionality. For systems processing millions of records — fintech order books, game ECS components, network packet buffers — this compounds into significant gains in cache efficiency, bandwidth, and cost.

`struct-align` finds these wasted bytes automatically.

---

## What it does

- Analyzes C/C++ struct and class definitions
- Reports current layout, padding, and total size per platform (`x86_64-linux`, `x86_64-windows`, `x86_32`)
- Suggests an optimal field reordering
- Surfaces results inline in VSCode or as JSON for CI/CD

---

## Quickstart — CLI

```bash
# Build from source (see "Build from source" below)

# Analyze a header
./struct-align my_header.hpp

# Machine-readable JSON output
./struct-align my_header.hpp --json --platform=x86_64-linux
```

Distribution-channel installs (`brew install`, `apt install`, `winget install`) will be added once the project ships v1.0.

---

## VSCode extension

The VSCode extension is a Phase 3 deliverable. When published, it will be installable from the VSCode Marketplace.

---

## Configuration

`struct-align` reads configuration from CLI flags, environment, a project file, and a user-global file — in that precedence order. See [docs/adr/0008-configuration.md](docs/adr/0008-configuration.md) for the full model.

Common settings:
- `--platform=x86_64-linux | x86_64-windows | x86_32`
- `--variant=lightweight | libclang`
- `--json` — machine-readable output
- `--no-config` — skip project / user config files (useful for CI determinism)

A project may carry a `struct-align.config.json` at its root for custom-type registrations and other per-project settings.

---

## Build from source

### Requirements

- C++20 compiler (gcc-12+, clang-15+, MSVC 19.34+)
- CMake 3.20+
- Git
- Optional: libclang for Variant B (deep analysis)
- Optional: Emscripten 3.1.74 for the WASM build

### Standard build

```bash
git clone <repo>
cd struct-align
cmake -S . -B build -DBUILD_TESTS=ON
cmake --build build
ctest --test-dir build
sudo cmake --install build         # optional, system install
```

### CMake options

| Option | Default | Purpose |
|---|---|---|
| `BUILD_TESTS` | `ON` | Build the test suite |
| `BUILD_CLI` | `ON` | Build the `struct-align-cli` binary |
| `BUILD_WASM` | `OFF` | Build the WASM module (requires Emscripten) |
| `BUILD_LIBCLANG_PARSER` | `OFF` | Build Variant B (requires libclang-dev) |
| `STRUCT_ALIGN_TIDY_PROFILE` | `aggressive` | clang-tidy profile: `aggressive` or `balanced` |
| `STRUCT_ALIGN_DEV` | `OFF` | Enable dev-only checks/asserts |

### WASM build (used by the VSCode extension)

```bash
emcmake cmake -S . -B build-wasm -DBUILD_WASM=ON -DBUILD_CLI=OFF -DBUILD_TESTS=OFF
emmake cmake --build build-wasm
```

### Variant B (libclang-based deep analysis)

```bash
# Install libclang first (see docs/adr/0004-libclang-variant-b.md per OS)
cmake -S . -B build -DBUILD_LIBCLANG_PARSER=ON
cmake --build build
```

---

## CI / pre-commit integration

`struct-align-cli` ships a `--strict` flag that returns a non-zero exit code when any analyzed struct has reorder savings ≥ `paddingThreshold`. This makes it suitable as a gate in:

### [pre-commit](https://pre-commit.com)

The repo exposes a [`.pre-commit-hooks.yaml`](.pre-commit-hooks.yaml) with two hooks:

```yaml
# .pre-commit-config.yaml in the consumer project
repos:
  - repo: https://github.com/vesangelov/vscode-aligned-extension
    rev: v1.0.0
    hooks:
      - id: struct-align          # text output, blocks commit on padding regressions
      # - id: struct-align-json   # JSON output for CI annotation tooling
```

`struct-align-cli` must already be on `$PATH`. Build & install:

```bash
cmake -S . -B build && cmake --build build -j
sudo install -m 0755 build/struct-align-cli /usr/local/bin/
```

### Plain CI step

```yaml
- name: struct-align gate
  run: |
    find src -name '*.hpp' -o -name '*.cpp' \
      | xargs -I{} struct-align-cli --strict --json {} \
      || (echo "::error::struct padding regression — run struct-align locally" && exit 1)
```

The `--threshold=<N>` flag tunes the strictness:

```bash
struct-align-cli --strict --threshold=10 src/foo.hpp   # only fails ≥ 10% padding
struct-align-cli --strict --threshold=0  src/foo.hpp   # any reorder opportunity fails
```

---

## How it works

Architecture and design decisions are recorded as ADRs in [docs/adr/](docs/adr/). Start with the [index](docs/adr/README.md) — each ADR is small, focused, and explains a single decision.

For Developers picking up the project: read [HANDOFF.md](HANDOFF.md) first.

---

## Project structure

```
src/
  core/         platform-independent analysis library (header-only C++20)
  parser/       lightweight (Variant A) and libclang (Variant B) parsers
  cli/          command-line frontend
  wasm/         Emscripten bindings (Phase 3+)
extension/      VSCode extension (TypeScript) — Phase 3+
test/           unit + integration tests + fixtures
docs/adr/       architecture decision records
docs/schema/    JSON schemas for output and configuration
cmake/          build helpers (clang-tidy profiles, toolchain files)
```

---

## Contributing

1. Open an issue for any non-trivial change before sending a PR.
2. Run `cmake -B build && cmake --build build && ctest --test-dir build` locally — must be green.
3. Run `clang-format -i` on changed files.
4. CI must be green on all required jobs (Linux, macOS, Windows, format-check, tidy-check).

See [HANDOFF.md](HANDOFF.md) for the full implementation plan and conventions.

---

## License

[MIT — see LICENSE](LICENSE)
