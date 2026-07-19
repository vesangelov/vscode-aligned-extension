# struct-align

> Find and fix wasted space in your C/C++ structs.

[![CI](https://github.com/vesangelov/vscode-aligned-extension/actions/workflows/ci.yml/badge.svg)](https://github.com/vesangelov/vscode-aligned-extension/actions/workflows/ci.yml)
[![Marketplace](https://img.shields.io/visual-studio-marketplace/v/vesangelov.struct-align?label=Marketplace)](https://marketplace.visualstudio.com/items?itemName=vesangelov.struct-align)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)

---

## Why struct padding matters

C and C++ lay out struct fields **in declaration order**. Every field must start at an offset that is a multiple of its alignment requirement. When consecutive fields have mismatched alignments, the compiler silently inserts **padding bytes** to satisfy the constraint. Those bytes are never written and never read — they exist only to keep the next field aligned.

### A concrete example

```cpp
struct Order {
    char     order_type;   //  1 byte,  align 1
    double   price;        //  8 bytes, align 8
    uint32_t quantity;     //  4 bytes, align 4
    uint64_t order_id;     //  8 bytes, align 8
};
```

The data payload is 21 bytes. The compiler allocates **32 bytes**:

```
Offset  Size  Field
──────  ────  ─────────────────────────
  0      1    order_type  (char)
  1      7    ░░░░░░░ padding ░░░░░░░    ← 7 bytes wasted: price needs align 8
  8      8    price       (double)
 16      4    quantity    (uint32_t)
 20      4    ░░░░ padding ░░░░           ← 4 bytes wasted: order_id needs align 8
 24      8    order_id    (uint64_t)
──────  ────
 32     total  (11 bytes padding, 34%)
```

Running `struct-align` on this file:

```
$ struct-align-cli order.hpp

struct-align analysis (x86_64-linux)
  input: order.hpp
  variant: lightweight

=== struct Order (32 bytes) ===
  Alignment: 8
  Padding:   11 bytes (34.38%)

  ⚡ Suggested reorder saves 8 bytes (32 → 24):
    price
    order_id
    quantity
    order_type
```

Apply the suggestion — move largest-alignment fields first:

```cpp
struct Order {
    double   price;        //  8 bytes, align 8 — offset  0
    uint64_t order_id;     //  8 bytes, align 8 — offset  8
    uint32_t quantity;     //  4 bytes, align 4 — offset 16
    char     order_type;   //  1 byte,  align 1 — offset 20
                           //  3 bytes trailing padding (struct size rounds up to align 8)
};                         //  24 bytes total
```

```
Offset  Size  Field
──────  ────  ─────────────────────────
  0      8    price       (double)
  8      8    order_id    (uint64_t)
 16      4    quantity    (uint32_t)
 20      1    order_type  (char)
 21      3    ░░░ padding ░░░            ← 3 bytes unavoidable trailing (align-8 struct)
──────  ────
 24     total  (3 bytes padding, 12.5%)
```

**8 bytes saved per instance** — a 25% reduction — with identical functionality and zero semantic change.

### Why it compounds

A single struct saving 8 bytes looks trivial. The impact scales with access patterns:

| Scenario | Instances | Savings |
|---|---|---|
| In-memory order book | 1 000 000 | 8 MB |
| Game ECS component | 100 000 | 800 KB |
| Network packet descriptor | 500 000 | 4 MB |

More importantly, a smaller struct means **more instances per cache line** (64 bytes on x86). With the original 32-byte layout, two `Order`s fill a cache line exactly. With the 24-byte layout, two `Order`s fit with 16 bytes to spare — meaning a tight loop over an array of `Order`s sees fewer cache misses and higher throughput.

`struct-align` finds these wasted bytes automatically, in real time as you type (VSCode extension) or as a CI gate that blocks padding regressions before they land.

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

Distribution-channel installs (`brew install`, `apt install`, `winget install`) are on the v1.x roadmap. Until then, build the CLI from source (see [Build from source](#build-from-source) below).

---

## VSCode extension

Install from the Marketplace: [struct-align on Visual Studio Marketplace](https://marketplace.visualstudio.com/items?itemName=vesangelov.struct-align), or from the command line:

```bash
code --install-extension vesangelov.struct-align
```

Full extension documentation lives in [extension/README.md](extension/README.md).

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
    rev: v1.0.0                 # pin to a release tag; `main` also works
    hooks:
      - id: struct-align          # text output, blocks commit on padding regressions
      # - id: struct-align-json   # JSON output for CI annotation tooling
```

> `rev` must reference an existing git tag or SHA. Create one with
> `git tag v1.0.0 && git push --tags` before publishing this reference.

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
  wasm/         Emscripten bindings — powers the VSCode extension
extension/      VSCode extension (TypeScript + bundled WASM)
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
4. CI must be green on the push (Linux, macOS, Windows, format-check, tidy-check).

See [HANDOFF.md](HANDOFF.md) for the full implementation plan and conventions.

---

## Feedback & support

| Channel                                                                                    | Best for                                                    |
| ------------------------------------------------------------------------------------------ | ----------------------------------------------------------- |
| [GitHub Issues](https://github.com/vesangelov/vscode-aligned-extension/issues)             | Bug reports, feature requests, reproducible wrong layouts   |
| [GitHub Discussions](https://github.com/vesangelov/vscode-aligned-extension/discussions)   | Questions, ideas, sharing use cases                          |
| Email: <vesangelov1992@gmail.com>                                                          | Private security reports, non-public feedback                |

For bugs, please include: the smallest struct that reproduces the issue, your target platform + compiler, and — if using the VSCode extension — the output of `struct-align: Show output channel`.

---

## License

[MIT — see LICENSE](LICENSE)
