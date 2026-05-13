# struct-align — VSCode extension

> Find and fix wasted space in your C/C++ structs.

Real-time struct layout analyzer for C/C++ files. Highlights padding that can
be eliminated by reordering fields, with one-click Quick Fix (planned).

This extension is the front-end for the [struct-align](../README.md) C++ core
library. The lightweight Variant A analysis runs in-process via a WASM module
on every edit; the libclang-based Variant B (planned) is invoked on save for
deeper analysis.

## Features

- **Real-time padding hints** on every keystroke (lightweight WASM analysis).
- **Configurable target platform**: `x86_64-linux`, `x86_64-windows`, `x86_32`.
- **Stdlib-aware** heuristic for `std::string`, `std::vector<T>`, … — choose
  `libstdcxx`, `libcxx`, or `msvc-stl` to match your compiled binary.
- **Honest diagnostics**: never lies about layout — flags bitfields, packed
  attributes, virtual methods, and unknown types instead of producing wrong
  numbers.

## Settings

| Key | Default | Description |
|---|---|---|
| `structAlign.platform` | `x86_64-linux` | Target ABI for layout calculation |
| `structAlign.stdlibImpl` | `libstdcxx` | Stdlib heuristic column |
| `structAlign.variant` | `lightweight` | `lightweight` (WASM) or `libclang` (CLI subprocess) |
| `structAlign.paddingThreshold` | `5` | Minimum padding % to suggest reorder |
| `structAlign.enableRealTime` | `true` | Analyze on every edit |

## Commands

- `struct-align: Analyze current file` — manual run.

## How it works

The C++ pipeline (Stages 1–4 → optimize → JSON) is compiled to WebAssembly
via Emscripten. The extension's TypeScript layer loads the WASM module
lazily on first analysis, then runs it in-process — no subprocess, no
file-system access, no external dependencies.

Architecture: see [docs/adr/](../docs/adr/) — start with
[ADR-0001](../docs/adr/0001-wasm-integration.md) for the WASM integration
decision and [ADR-0010](../docs/adr/0010-parser-spec.md) for what the
analyzer actually detects.

## Development

```sh
# Build the WASM module (requires Emscripten emsdk 3.1.74)
emcmake cmake -S .. -B ../build-wasm -DBUILD_WASM=ON -DBUILD_CLI=OFF -DBUILD_TESTS=OFF
emmake cmake --build ../build-wasm
cp ../build-wasm/struct_align.{js,wasm} ./wasm/

# Build the TypeScript extension
npm install
npm run build

# Run in VSCode dev host
# (F5 in VSCode with this folder open)
```

## License

[MIT — see LICENSE](../LICENSE)
