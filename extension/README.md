# struct-align — VSCode extension

> Find and fix wasted space in your C/C++ structs.

Real-time struct layout analyzer for C/C++ files. Highlights padding that can
be eliminated by reordering fields, with one-click Quick Fix and a hover
popup showing the full byte map.

The lightweight Variant A analysis runs in-process via a WASM module on every
edit; the libclang-based Variant B (planned) is invoked on save for deeper
analysis.

## Features

- **Real-time padding hints** on every keystroke (lightweight WASM analysis).
- **Quick Fix** — apply the suggested field reorder with one click.
- **Hover popup** — full byte layout per struct, plus per-field offset/padding.
- **Configurable target platform**: `x86_64-linux`, `x86_64-windows`, `x86_32`.
- **Stdlib-aware** heuristic for `std::string`, `std::vector<T>`, ... — choose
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
| `structAlign.devSchemaValidation` | `false` | Validate WASM output against JSON Schema (dev only) |

## Commands

- `struct-align: Analyze current file` — manual run.

## How it works

The C++ pipeline (Stages 1-4 -> optimize -> JSON) is compiled to WebAssembly
via Emscripten. The extension's TypeScript layer loads the WASM module
lazily on first analysis, then runs it in-process — no subprocess, no
file-system access, no external dependencies.

## License

MIT
