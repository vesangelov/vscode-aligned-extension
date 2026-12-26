# struct-align

> Find and fix wasted space in your C/C++ structs — without leaving the editor.

![The Memory layout view next to the code: every struct as a strip of bytes, and the selected one before and after reordering](https://raw.githubusercontent.com/vesangelov/vscode-aligned-extension/main/extension/images/layout.png)

[![Marketplace](https://img.shields.io/visual-studio-marketplace/v/vesangelov.struct-align?label=Marketplace)](https://marketplace.visualstudio.com/items?itemName=vesangelov.struct-align)
[![Installs](https://img.shields.io/visual-studio-marketplace/i/vesangelov.struct-align)](https://marketplace.visualstudio.com/items?itemName=vesangelov.struct-align)
[![CI](https://github.com/vesangelov/vscode-aligned-extension/actions/workflows/ci.yml/badge.svg)](https://github.com/vesangelov/vscode-aligned-extension/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)

`struct-align` is a real-time layout analyzer for C and C++ structs. As you
type, it highlights padding bytes the compiler silently inserted between your
fields and offers a one-click reorder that recovers them — typically 10–40%
of the struct's size, with zero functional change.

---

## Why struct padding matters

C and C++ lay out struct fields **in declaration order**. Each field must sit
at an offset that is a multiple of its alignment. When the next field needs
more alignment than the running offset provides, the compiler inserts
**padding bytes** — silent, invisible, and free in CPU terms but costly in
memory and cache.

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
— eleven bytes are padding the developer never wrote. Reorder by alignment
(largest first) and the same data fits in **24 bytes**:

```cpp
struct Order {
    double   price;
    uint64_t order_id;
    uint32_t quantity;
    char     order_type;
};
```

That's **25% less memory**, with identical semantics. For systems processing
millions of records — fintech order books, ECS components, network packet
buffers, blockchain account state — this compounds into measurable gains in
cache pressure, bandwidth, and dollar cost per request.

`struct-align` finds these wasted bytes automatically, every time you save.

---

## Features

- **Real-time padding diagnostics** on every keystroke, powered by an
  in-process WebAssembly analyzer. No subprocess, no filesystem access — the
  analyzer is sandboxed inside the extension host.
- **Memory layout view** — every struct in the file as a strip of memory, and
  the selected one drawn byte by byte, now and reordered. Each run of padding is
  explained in plain words. See [below](#the-memory-layout-view).
- **Code lens** above every struct: size, alignment, padding, and a one-click
  reorder when it helps.
- **Quick Fix code action** — apply the suggested reorder with a single
  click. Comments, attributes and initializers travel with their member. When a
  struct can't be rewritten safely, you get the suggested order and the reason.
- **Workspace scan** — *Find wasteful structs in workspace* ranks every struct
  that would shrink and exports the list as Markdown.
- **Size guard** — a code action adds a `static_assert` that pins a struct's
  current size.
- **Hover popup** showing the full byte map per struct (offset, size, field
  name, type) plus a per-field summary (offset, alignment, padding before,
  parent struct). Structs larger than a cache line show how many they span and
  which members are split across two.
- **Deep analysis (libclang)** — opt-in for projects where the lightweight
  analyzer can't resolve a custom type. Resolves templates, inheritance, and
  stdlib types exactly, using your existing `compile_commands.json`.
- **Multi-platform layout**: target `x86_64-linux`, `x86_64-windows`, or
  `x86_32`. Stdlib-aware heuristics (`libstdcxx`, `libcxx`, `msvc-stl`) for
  `std::string`, `std::vector<T>`, and the other usual suspects.
- **Honest about limits** — flags bitfields, packed structs, virtual
  methods, and unknown types instead of silently producing wrong numbers.
- **Configurable via 5-level cascade**: CLI flags > env vars > project
  config > user-global config > defaults. Register custom types (opaque
  handles, third-party objects) with explicit size and alignment.

---

## The Memory layout view

Click the size shown above a struct, the layout icon in the editor's title bar,
or the *struct-align* item in the status bar.

- **The list** shows each struct as a strip: coloured blocks are members, hatched
  blocks are padding. Tick **Only wasteful** to keep the ones worth changing.
- **The map** has one row per 8 bytes. A member has the same colour before and
  after, so you can see where it goes. Point at one to follow it.
- **Why there is padding** says which member needs the gap, and why.
- **Reorder fields** applies the suggestion; clicking a member goes to its line.

The view follows your cursor and updates as you type. Colours adapt to light,
dark and high-contrast themes.

![The same view in a light theme](https://raw.githubusercontent.com/vesangelov/vscode-aligned-extension/main/extension/images/layout-light.png)

---

## Quick start

1. Install the extension from the Marketplace
   (or `code --install-extension vesangelov.struct-align`).
2. Open any `.c`, `.cpp`, `.hpp`, `.cc`, or `.h` file containing a `struct`
   declaration.
3. Padding above the `structAlign.paddingThreshold` (default 5%) gets a
   warning squiggle on the struct's first line.
4. Click the code lens above the struct, or the lightbulb 💡, to reorder.
5. Hover any struct or field for the full byte-map / per-field view.

Reordering changes the struct's binary layout and the meaning of positional
initializers (`Order o{'A', 1.0}`). Leave structs alone that are written to disk,
sent over the network or shared with other binaries. To silence one:

```cpp
// struct-align: ignore
struct WireHeader { ... };
```

If a member's type is defined in another file, tell the analyzer its size, or
use deep analysis:

```cpp
struct Player {
    // @struct-align: size=24 align=8
    Transform transform;
    char      team;
};
```

For optional deep (libclang) analysis on save:

1. Install `libclang-dev` (Linux), `Xcode Command Line Tools` (macOS), or
   the LLVM Windows installer.
2. Build and install `struct-align-cli` from
   [the project repo](https://github.com/vesangelov/vscode-aligned-extension)
   with `-DBUILD_LIBCLANG_PARSER=ON`.
3. Set `structAlign.deepAnalysis` to `on-save`.

---

## Settings

| Key                                    | Default            | Description                                                                                                                       |
| -------------------------------------- | ------------------ | --------------------------------------------------------------------------------------------------------------------------------- |
| `structAlign.platform`                 | `x86_64-linux`     | Target ABI for layout calculation.                                                                                                |
| `structAlign.stdlibImpl`               | `libstdcxx`        | Stdlib heuristic column for `std::string`, `std::vector<T>`, etc.                                                                 |
| `structAlign.paddingThreshold`         | `5`                | Minimum padding percent to surface as a diagnostic.                                                                               |
| `structAlign.enableRealTime`           | `true`             | Analyze on every edit; disable to only analyze on open and save.                                                                  |
| `structAlign.codeLens`                 | `true`             | Show size, alignment and padding above every struct.                                                                              |
| `structAlign.cacheLineSize`            | `64`               | Cache line size in bytes for the hover and code lens; `0` disables the check.                                                     |
| `structAlign.notes`                    | `important`        | Analyzer notes in the Problems panel: `off`, `important` (why a result is incomplete) or `all`.                                   |
| `structAlign.deepAnalysis`             | `off`              | When to invoke Variant B: `off`, `on-save`, or `on-demand`.                                                                       |
| `structAlign.cliPath`                  | `""` (auto-detect) | Path to `struct-align-cli`. Auto-discovered from `PATH` and `~/.local/bin`.                                                       |
| `structAlign.compileCommandsPath`      | `""` (walk up)     | Explicit `compile_commands.json` path. Empty = libclang walks up from the source file.                                            |
| `structAlign.deepAnalysisTimeoutSec`   | `5`                | Hard timeout for the libclang subprocess.                                                                                         |
| `structAlign.devSchemaValidation`      | `false`            | Validate the WASM module's JSON output against the embedded ADR-0003 schema on every analysis. Off by default; enable for dev.    |

---

## Commands

| Command                                            | Description                                            |
| -------------------------------------------------- | ------------------------------------------------------ |
| `struct-align: Analyze current file (lightweight)` | Manual one-shot of the Variant A analysis.             |
| `struct-align: Run deep analysis (libclang)`       | Manual one-shot of Variant B (no setting needed).      |
| `struct-align: Show memory layout`                  | Draw the structs of the current file byte by byte.     |
| `struct-align: Reorder all structs in current file`  | Apply every reorder that is safe to automate.          |
| `struct-align: Find wasteful structs in workspace`  | Rank all structs that would shrink, across all files.  |
| `struct-align: Show output channel`                | Reveal the extension's "struct-align" output channel.  |

---

## How it works

The struct-align core is a C++20 layout calculator + optimizer, compiled to
WebAssembly via Emscripten. The extension's TypeScript layer loads the WASM
module lazily on first analysis, then calls it in-process — no spawn, no
file I/O, no temp files.

Deep analysis (Variant B) routes through a native `struct-align-cli`
subprocess that uses libclang for full type resolution. Results are merged
with Variant A diagnostics under a distinct source label so you can tell
which layer produced which warning.

Architectural decisions are recorded as ADRs in the
[project repository](https://github.com/vesangelov/vscode-aligned-extension/tree/main/docs/adr).

---

## Modelled constructs

| Construct                                    | Status                              |
| -------------------------------------------- | ----------------------------------- |
| Primitive types + pointers + arrays          | ✅ full layout + reorder            |
| Stdlib types (`std::string`, `std::vector`)  | ✅ via stdlib heuristic table       |
| Custom types (in-file cascade or registry)   | ✅                                  |
| Virtual methods (vtable pointer)             | ✅ modelled, pinned at offset 0     |
| Single non-virtual inheritance               | ✅ incl. polymorphic and empty bases |
| Anonymous structs / unions, `alignas`        | ✅ full layout                      |
| Enums, aliases, constant array sizes         | ✅ when defined in the same file    |
| Unions                                       | ✅ size + alignment (no reorder)    |
| `#pragma pack` / `__attribute__((packed))`   | ✅ honored for size (no reorder)    |
| Bitfields                                    | ✅ total size (no reorder)          |
| `[[no_unique_address]]`                      | ✅ detect + warn                    |

## Known limitations

- **Multiple / virtual inheritance** — detected and flagged with
  `INHERITANCE_UNSUPPORTED`; layout not modelled (ADR-0012 defers this to
  v2.0 because it needs non-linear field placement).
- **Types and constants from other files** — the real-time analyzer sees one
  file at a time. A struct using a type it can't find is reported as
  incomplete, without a suggestion. Use a `@struct-align` annotation or deep
  analysis.
- **Uninstantiated templates** — no concrete size, skipped with an
  `UNSUPPORTED_FEATURE` info diagnostic. Instantiate via a `using`
  declaration to make them visible.
- **Bitfield / packed / union optimization** — layout is reported
  correctly but no reorder is suggested. Reordering these changes wire
  format / ABI and is deliberately never proposed.

The forward roadmap lives in
[ADR-0012](https://github.com/vesangelov/vscode-aligned-extension/blob/main/docs/adr/0012-feature-roadmap.md).

---

## Feedback & support

| Channel                                                                                                                      | Best for                                                    |
| ---------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------- |
| [GitHub Issues](https://github.com/vesangelov/vscode-aligned-extension/issues)                                               | Bug reports, feature requests, reproducible incorrect layouts |
| [GitHub Discussions](https://github.com/vesangelov/vscode-aligned-extension/discussions)                                     | Questions, ideas, sharing use cases                          |
| Email: <vesangelovdev@gmail.com>                                                                                             | Private security reports, non-public feedback                |
| [Marketplace Q&A](https://marketplace.visualstudio.com/items?itemName=vesangelov.struct-align&ssr=false#qna)                  | Quick end-user questions inside VSCode                       |

When reporting a bug or an incorrect layout, please include:

1. **The smallest struct that reproduces the issue** — one file, one struct,
   no external types if possible.
2. **Output of `struct-align: Show output channel`** — timestamps + the
   diagnostic codes emitted make triage minutes instead of hours.
3. **Your `structAlign.*` settings** — paste the relevant block from
   `settings.json` (particularly `platform`, `stdlibImpl`,
   `deepAnalysis`).
4. **Expected vs actual layout** — what `sizeof/alignof` your compiler
   reports and what the extension reports.

Feature ideas are welcome even when incomplete. If you have a real-world
struct that hits a limitation above, an issue with the offending code +
"here's what I wish the tool said" is exactly the input v1.x releases are
prioritised from.

---

## License

[MIT](LICENSE) © vesangelov.
