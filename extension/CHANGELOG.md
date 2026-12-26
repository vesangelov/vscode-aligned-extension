# Change Log

All notable changes to the **struct-align** extension are recorded here.
The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/);
the project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [1.2.0] — 2026-12-26

### Fixed

- **Quick Fix, field highlights and field hovers pointed at the wrong lines**
  unless the struct started on line 1 of the file. Field lines were counted from
  the struct's opening brace.
- **Wrong sizes are gone for everyday code.** All of these used to be dropped or
  miscounted, sometimes producing a bogus suggestion:
  `std::vector<T>` and every other templated standard type, enums,
  `struct Node* next`, `typedef struct { … } Name`, aliases of non-primitive
  types, array sizes given by a constant or expression, `alignas`, brace
  initializers, `std::function<…>` members, anonymous structs and unions,
  `final` classes, export macros, `wchar_t`/`uintptr_t`/`char32_t`, trailing
  `__attribute__((packed))`, and structs following a function or template.
- **Bitfields** follow the real System V and Microsoft rules, including
  storage shared with neighbouring members, `: 0` and unnamed bitfields.
- **Inheritance** models polymorphic bases, empty bases and reuse of a base's
  tail padding. Suggestions can no longer be larger than the original.
- **`#pragma pack(push/pop)`** is a proper stack.
- **`x86_32`** uses the i386 System V ABI: `double` and 64-bit integers are
  4-byte aligned inside structs, `long double` is 12 bytes.
- A struct with a member of unknown type is reported as *incomplete* and never
  gets a suggestion; neither do structs that contain it.
- **Deep analysis** no longer reports structs from included headers at lines of
  the open file, honours `structAlign.platform`, parses `.c` files as C, and
  doesn't suggest reordering packed structs.
- Closing a file no longer brings its diagnostics back; changing a setting
  re-analyzes open files; `enableRealTime: false` analyzes on save as
  documented; git diff views are left alone.

### Added

- **Memory layout view**: every struct in the file as a strip of memory, the
  selected one byte by byte before and after reordering, and the reason for each
  run of padding. Open it from the code lens, the editor title bar or the status
  bar.
- **Code lens** above each struct with size, alignment, padding and a one-click
  reorder (`structAlign.codeLens`).
- **Find wasteful structs in workspace** — a ranked list of every struct that
  would shrink, exportable as Markdown.
- **Reorder all structs in current file**.
- **Add `static_assert`** code action that pins a struct's current size.
- **`// struct-align: ignore`** on or above a struct silences it.
- **Cache-line information** in hovers (`structAlign.cacheLineSize`).
- The Quick Fix keeps multi-line members and the comments above them together,
  warns when a struct is initialized by position, and shows the suggested order
  with a reason when it can't edit the file safely.
- The status bar shows how many bytes the current file could save.

### Changed

- Analyzer notes are informational instead of warnings, and only the ones that
  explain an incomplete result are shown (`structAlign.notes`).
- Clicking the status bar item opens the layout view instead of the output
  channel.
- The extension activates when a C-family file is opened, not at every startup.
- `structAlign.variant` is deprecated; it never had an effect.
- JSON schema 1.1.0: adds `is_partial` and `source_end_line`.

## [1.1.0] — 2026-08-03

### Added

- **Polymorphic struct optimization** — virtual-method-bearing structs now get
  full layout analysis with a synthetic `__vtable_ptr` field at offset 0
  (8 bytes on 64-bit, 4 bytes on 32-bit). The optimizer keeps the vtable
  pinned at position 0 while reordering the rest by alignment. Closes the
  correctness gap from v1.0 where polymorphic structs were detected but
  silently excluded from optimization (ADR-0012 §"Virtual methods").
- **Single non-virtual inheritance optimization** — derived structs whose
  base is resolvable (in-file cascade for Variant A, libclang for Variant B)
  now show a synthetic `__base` field at offset 0 carrying the base's
  size and alignment. The optimizer reorders the derived's own fields
  while keeping the base subobject pinned (ADR-0012 §"Inheritance").
- New JSON `kind: "vtable"` and `kind: "base"` for synthetic fields so
  consumers can render them distinctly from real fields.
- New diagnostic codes:
  - `INHERITANCE_UNRESOLVABLE` — single non-virtual base that the cascade
    couldn't find; layout reported without `__base`, optimization excluded.
  - `INHERITANCE_UNSUPPORTED` — multiple / virtual inheritance, or the
    polymorphism+inheritance combo; deferred to v2.0.
- **`#pragma pack` / `__attribute__((packed))` — accurate size & offsets** —
  packed structs now report the correct `total_size` and per-field offsets
  under the effective pack value (`1` for `__attribute__((packed))`; `N`
  for `#pragma pack(N)`). Optimization stays disabled for these structs —
  reordering would change wire format / ABI (ADR-0012 §"Packing", ADR-0017).
  New info diagnostic `STRUCT_PACKING_ENFORCED` explains why no reorder is
  offered. (`#pragma pack` push/pop stack semantics remain v2.0.)
- **Bitfield total-size modeling** — bitfields are now packed using the
  System V / GCC-Clang storage-unit algorithm: consecutive same-type
  bitfields share a unit, a new unit opens on type change or bit overflow,
  and regular fields following bitfields close the open unit and get
  correct offsets. Optimization remains disabled for bitfield ordering
  (deferred to v2.0).
- **Unions — size/alignment modeling** — union members are laid out at
  offset 0 with `total_size` computed from the largest member rounded up
  to alignment. Never reordered (`optimized` is always `null`);
  `kind: "union"` in the JSON output identifies them.
- **`[[no_unique_address]]` — detection** — the attribute is stripped so
  the field still parses normally, and a `NO_UNIQUE_ADDRESS_DETECTED`
  diagnostic notes the field. Modeling the conditional storage overlap
  itself is deferred to v2.0.

### Changed

- `VIRTUAL_METHOD_DETECTED` warning message now reflects that the vtable
  pointer **is** modeled (previously said "not modeled in v1.0").


## [1.0.0] — 2026-05-24

Initial public release.

### Added

- **Real-time layout analysis** on every keystroke for C and C++ files
  (`.c`, `.h`, `.cpp`, `.hpp`, `.cc`, `.hh`, plus Objective-C and CUDA-C++).
  Powered by an in-process WebAssembly module — no subprocess, no
  file-system access from the analyzer.
- **Padding diagnostics** as VSCode `Warning`-severity squiggles when a
  struct's padding percentage exceeds `structAlign.paddingThreshold`
  (default 5%). The first field of every wasteful gap is highlighted
  with a "💡 N bytes padding" inline decoration.
- **Quick Fix code action** — "Reorder fields to save N bytes" — applies
  the optimizer's suggested field order via a single workspace edit. The
  edit preserves comments, attributes, bitfield specifications, and
  inline initializers.
- **Hover popup** with the full byte map per struct (offset, size, field
  name, type) and a per-field summary showing offset, alignment, padding
  before, and parent struct.
- **Deep analysis (Variant B, libclang-backed)** opt-in via
  `structAlign.deepAnalysis` (`off` | `on-save` | `on-demand`). Spawns a
  native `struct-align-cli` subprocess; results are merged with Variant A
  diagnostics under a distinct source label.
- **5-level configuration cascade** per ADR-0008 — CLI flags > env vars >
  project `struct-align.config.json` > user-global config > built-in
  defaults. Custom type registration (`structAlign.types`) lets you
  declare the size and alignment of opaque/external types.
- **Status bar item** with current analyzer state and quick access to the
  output channel.

### Settings

- `structAlign.platform` (default `x86_64-linux`) — target ABI for layout.
- `structAlign.stdlibImpl` (default `libstdcxx`) — stdlib heuristic column.
- `structAlign.variant` (default `lightweight`) — `lightweight` (WASM) or
  `libclang` (CLI subprocess) for the on-edit analysis pass.
- `structAlign.paddingThreshold` (default `5`) — minimum padding percent
  to surface as a diagnostic.
- `structAlign.enableRealTime` (default `true`) — toggle on-edit analysis.
- `structAlign.deepAnalysis` (default `off`) — when/how to invoke
  Variant B.
- `structAlign.cliPath` — explicit path to `struct-align-cli` (auto-
  discovered from `PATH` and `~/.local/bin` otherwise).
- `structAlign.compileCommandsPath` — explicit path to
  `compile_commands.json` for Variant B (walked up from the source file
  otherwise).
- `structAlign.deepAnalysisTimeoutSec` (default `5`) — hard timeout for
  the libclang subprocess.

### Commands

- `struct-align: Analyze current file` — manual run of the
  lightweight pass.
- `struct-align: Run deep analysis on current file` — manual run of the
  libclang subprocess (no setting toggle required).
- `struct-align: Show Output` — reveal the extension's output channel.

### Known limitations

- Single-inheritance and virtual-method-bearing structs are reported with
  diagnostics but no reorder suggestion is offered (see
  [ADR-0012](https://github.com/vesangelov/vscode-aligned-extension/blob/main/docs/adr/0012-feature-roadmap.md)
  for the v1.x roadmap).
- Bitfields, `#pragma pack`, and `[[no_unique_address]]` are detected and
  surfaced as warnings; their precise layout is not modeled in v1.0.
- Template specializations are only analyzed if the file already provides
  explicit instantiation — uninstantiated templates have no concrete size.

[Unreleased]: https://github.com/vesangelov/vscode-aligned-extension/compare/v1.2.0...HEAD
[1.2.0]: https://github.com/vesangelov/vscode-aligned-extension/compare/v1.1.0...v1.2.0
[1.1.0]: https://github.com/vesangelov/vscode-aligned-extension/compare/v1.0.0...v1.1.0
[1.0.0]: https://github.com/vesangelov/vscode-aligned-extension/releases/tag/v1.0.0
