# ADR-0010: Lightweight parser specification (Variant A)

**Status:** Accepted
**Date:** 2026-04-30
**Decision-maker:** Architect (with project owner)

## Context

Variant A is a regex/string-based C++ parser that runs inside the WASM module ([ADR-0001](0001-wasm-integration.md)) for real-time analysis on every keystroke. Unlike libclang ([ADR-0004](0004-libclang-variant-b.md)), it has no semantic information — only the source text in front of it.

[TASK_4.md](../../TASK_4.md) sketches "works for ~90% of cases" without defining what the other 10% does. This ADR closes that gap.

The parser must be:
- **Honest**: never silently produce wrong layout numbers. When in doubt, emit a Diagnostic and skip.
- **Resilient**: a single bad struct must not break analysis of the rest of the file.
- **Predictable**: identical input on different platforms produces identical Diagnostics.

## Decision

A **four-stage pipeline** with a strict **input → behavior → diagnostic** contract per construct. The contract is the source of truth for the test fixtures.

## Public API

```cpp
namespace core {

struct ParseOptions {
    std::string filename;            // for diagnostic locations
    TargetPlatform platform;
    const Config* config;            // ADR-0008 (optional, may be null)
};

AnalysisResult parseSource(std::string_view source,
                           const ParseOptions& opts);

}  // namespace core
```

`AnalysisResult` per [ADR-0007](0007-error-handling.md): `structs[]`, `warnings[]`, `errors[]`. The function never throws on user input.

## Pipeline

```
Source text
    │
    ▼
┌──────────── Stage 1: LEXICAL PREPROCESSING ─────────────┐
│ • Strip /* … */ block comments (replace with spaces of  │
│   equal length to preserve byte offsets)                │
│ • Strip // line comments (replace tail with spaces),    │
│   EXCEPT lines matching the @struct-align: annotation   │
│   grammar — those are extracted into an annotation map  │
│   keyed by source line number                           │
│ • Replace string literals "..." and char literals '...' │
│   with same-length placeholders ("xxxx" / 'x')          │
│ • Output: clean source + annotations[] + literal map    │
└────────────────────────┬────────────────────────────────┘
                         ▼
┌──────────── Stage 2: SCOPE DISCOVERY ───────────────────┐
│ • Brace-balance walk: build tree of all { … } scopes    │
│ • Track namespace context for qualified_name            │
│ • Identify scopes preceded by struct/class/union        │
│ • Skip body-less declarations (struct Foo;)             │
│ • Collect typedef and using-alias declarations into a   │
│   same-file typedef map (see Q4 rules below)            │
│ • Detect #pragma pack and __attribute__((packed)) /     │
│   [[gnu::packed]] / [[gnu::packed]] adjacency to scopes │
│ • Detect any # preprocessor directive INSIDE a scope    │
│   → mark the scope as "preprocessor-tainted" (Q7)       │
│ Output: list of struct scopes + typedef map + flags     │
└────────────────────────┬────────────────────────────────┘
                         ▼
┌──────────── Stage 3: FIELD CLASSIFICATION ──────────────┐
│ For each struct scope, walk its top-level statements    │
│ (i.e., NOT statements inside a nested scope) and        │
│ classify each as one of:                                │
│   • access specifier   → skip                           │
│   • method/ctor/dtor   → skip + METHOD_SKIPPED info     │
│   • static member      → skip + STATIC_FIELD_SKIPPED    │
│   • friend / using     → skip                           │
│   • nested type def    → recursive analyze (Q3)         │
│   • bitfield           → flag, mark struct as           │
│                          BITFIELD_DETECTED (no opt)     │
│   • field declaration  → extract (declarator parser)    │
│   • other / ambiguous  → skip + LOG_TRACE               │
│                                                         │
│ Multi-declarator lines (int a, b, c;) are split per Q2  │
│ rules below.                                            │
└────────────────────────┬────────────────────────────────┘
                         ▼
┌──────────── Stage 4: TYPE RESOLUTION ───────────────────┐
│ Per field, run the ADR-0005 ladder:                     │
│   primitive → pointer → reference → array → annotation  │
│   → stdlib heuristic → in-file cascade → registry       │
│   → UNKNOWN_TYPE                                        │
│                                                         │
│ Output: FieldInfo with size, alignment, kind, source    │
│ location.                                               │
└──────────────────────────────────────────────────────────┘
                         ▼
              StructLayout via computeLayout
                         ▼
              optimizeLayout per ADR-0005
                         ▼
                    AnalysisResult
```

## Stage 1: Lexical preprocessing — rules

1. **Block comments** `/* … */` are replaced character-for-character with spaces, except `\n` which is preserved (so source line numbers remain accurate).
2. **Line comments** `// …` are scanned first for the annotation grammar:
   ```
   //  whitespace  @struct-align:  whitespace  size = <int>  whitespace  align = <int>
   ```
   Whitespace is flexible (any combination of spaces/tabs, single spaces around `=` and after `:`). On match, the annotation is extracted with `(line_number, size, align)` and the whole `//` segment is replaced with spaces (preserved for offset stability). Malformed `// @struct-align:` → emit `ANNOTATION_PARSE_ERROR` warning at that line; the line is otherwise stripped as a normal comment.
3. **String literals** `"…"` and **char literals** `'…'`:
   - Detect escapes: `\\`, `\"`, `\'`, `\n`, etc. — never let an escaped quote close the literal early.
   - Replace contents with placeholders of the same length: `"hello"` → `"xxxxx"`. The opening/closing quotes stay.
   - **All C++20 string literal prefixes** are recognized and stripped identically: unprefixed `"…"`, `u8"…"` (UTF-8), `u"…"` (char16), `U"…"` (char32), `L"…"` (wchar). The body inside the quotes is replaced regardless of prefix.
   - **Raw string literals** in any prefix combination (`R"delim(…)delim"`, `LR"…"`, `u8R"…"`, `uR"…"`, `UR"…"`) — detect the delimiter sequence after `R"`, replace the body up to the matching `)delim"`.
4. **Trigraphs / digraphs** — not handled. Out of scope (rare in modern C++; libclang would handle them in Variant B).

After Stage 1, `source.length()` is unchanged. Every byte offset in the original maps 1:1 to a byte offset in the cleaned source. This is critical for accurate `source_location` in Diagnostics.

## Stage 2: Scope discovery — rules

1. **Brace balancing** is done linearly: track open/close depth per character. After Stage 1, no braces appear inside strings/comments, so naive counting is safe.
2. **Struct/class/union detection**: scan tokens preceding `{`. The scope is a struct/class/union if the preceding non-whitespace tokens (skipping attributes like `[[…]]` and `__attribute__((…))`) match:
   ```
   ( "struct" | "class" | "union" )  [ <attribute-list> ]  [ <name> ]  [ ":" <base-list> ]
   ```
3. **Forward declarations** (`struct Foo;` with no `{`) are detected and **skipped silently** — never appear in output.
4. **Anonymous structs/unions** (no name) are skipped with `ANONYMOUS_STRUCT` warning.
5. **Inheritance** (`struct A : Base { … }`) → struct A is parsed; `INHERITANCE_IGNORED` warning is attached. The base size and vtable pointer are NOT modeled.
6. **Namespace context** — track `namespace foo { … }` scopes for qualified names. Anonymous namespaces (`namespace { … }`) are tracked but contribute no name component.
7. **Packing detection** — within 5 lines preceding a struct opening:
   - `#pragma pack(N)` (and the matching `#pragma pack(pop)` boundary) → mark scope, emit `PRAGMA_PACK_DETECTED` warning.
   - `__attribute__((packed))`, `[[gnu::packed]]`, `[[clang::packed]]` directly attached → mark scope, emit `PACKED_ATTRIBUTE_DETECTED` warning.
   - Both warnings: results may differ from compiler. We do **not** alter our layout calculation to honor packing in v1 (separate ADR if/when we do).
8. **Preprocessor directives inside scope** (Q7) — any `#` directive (`#if`, `#ifdef`, `#else`, `#endif`, `#define`, etc.) found between the struct's `{` and `}` → mark scope as preprocessor-tainted. Stage 3 will skip such structs with `UNSUPPORTED_FEATURE` warning ("preprocessor directives in struct body — analysis depends on configuration; use Variant B for accurate results").

### Typedef pre-pass (Q4)

Within Stage 2, build a same-file typedef map. Recognize **only**:

```cpp
typedef <primitive-type> <name>;          // typedef int MyInt;
using   <name> = <primitive-type>;        // using MyInt = int;
```

where `<primitive-type>` is exactly one token from the primitive type table ([src/core/types.hpp](../../src/core/types.hpp)) — `int`, `unsigned int`, `uint64_t`, `double`, etc. (multi-token primitives like `unsigned int` and `long long` are recognized as a unit).

**Explicitly NOT supported in v1:**
- Pointer typedefs (`typedef int* IntPtr;`)
- Array typedefs (`typedef int Arr[10];`)
- Function pointer typedefs (`typedef int (*Cb)(int);`)
- Template aliases (`template <typename T> using V = std::vector<T>;`)
- Qualified names (`typedef ns::T Name;`)
- Typedef-inside-class

Unsupported forms are recorded in the typedef map as **unresolvable** entries; fields of those types fall through to UNKNOWN_TYPE.

## Stage 3: Field classification — rules

Walk the top-level statements of each struct scope (statements that are direct children of the scope, not inside a nested `{…}`).

### Skip rules (no output, no diagnostic unless noted)

| Pattern | Action | Diagnostic |
|---|---|---|
| `public:` / `private:` / `protected:` | skip | none |
| Method line **starting with `virtual`** (or with `virtual` qualifier anywhere before the return type) | skip the method, **mark the struct as polymorphic** — exclude from optimization, do NOT emit `optimized` / `bytes_saved` | `VIRTUAL_METHOD_DETECTED` warning (struct-level, emitted once) |
| Method line containing `override` or `final` (without `virtual` keyword on this declaration) | same as virtual — these qualifiers imply an inherited virtual function | `VIRTUAL_METHOD_DETECTED` warning |
| Line ending in `;` containing `(` not in fn-pointer pattern (Q1), no virtual qualifier | method/ctor/dtor | aggregate `METHOD_SKIPPED` info (one per struct, count in message) |
| `<type-name>(<args>)` (no return type) | constructor | same as method |
| `~<type-name>(<args>)` (with optional `virtual` prefix) | destructor — if `virtual`, also mark struct as polymorphic | `METHOD_SKIPPED` info; **plus** `VIRTUAL_METHOD_DETECTED` if the destructor is virtual |
| Line starts with `static` | static member | aggregate `STATIC_FIELD_SKIPPED` info |
| `friend …;` | skip | none |
| `using …;` (in-class — distinct from alias declarations collected in Stage 2) | skip | none |
| `template<…>` | skip — template member templates not supported | `UNSUPPORTED_FEATURE` warning |
| `enum …` (in-class) | skip — nested enums not modeled | none |

### Process rules

| Pattern | Action | Diagnostic |
|---|---|---|
| Nested type def `struct Inner { … } [name];` | Recursive analyze (Q3) — Inner emitted as own struct; the field `name` (if present) becomes a field of the outer struct, resolved via in-file cascade | `IN_FILE_CASCADE_USED` info on outer |
| Bitfield: any field with `: <int>` in its declarator | The whole struct is marked BITFIELD_DETECTED; no `optimized` is produced | `BITFIELD_DETECTED` warning |
| Field declaration | Run declarator parser → type resolution | Per-resolution diagnostics |

### Declarator parser (handles Q1, Q2)

Given a line like `<base-type> <declarator-list> ;`, the parser:

1. Extracts the **base type** (longest prefix matching primitive table, typedef map, stdlib heuristic, or `<qualified-name>` with optional `<…>` template args using balanced-angle-bracket scan).
2. Splits the declarator list on **top-level commas** (commas not inside `(…)`, `[…]`, or `<…>`).
3. Per declarator, extracts:
   - Pointer/reference modifiers: leading `*`, `&`, `*const`, `* volatile`, `**`, etc.
   - Identifier (the field name).
   - Array suffix(es): `[N]`, `[N][M]` — N must be an integer literal in v1.
   - Optional initializer: `= <expr>` or `{<expr>}` — ignored.
4. Each declarator becomes a separate `FieldInfo`. If there are 2+ declarators on one line, emit `MULTIPLE_DECL_ON_LINE` warning **once per line**.

#### C/C++ pointer-binding rule (critical)

```cpp
int* a, b, c;     // a is int*, b is int, c is int  — NOT three pointers
```

The declarator parser MUST honor this — `*` binds to the individual declarator, not the base type. Mis-handling leads to wrong layout. This is a known C/C++ footgun; we get it right.

`const`, `volatile`, `mutable` qualifiers are stripped before resolution (they don't change size/alignment).

### Function pointer recognition (Q1)

Pattern (post-Stage-1 source):

```
<base-type>  (  <whitespace>*  \*  <whitespace>+  <identifier>  )  (  <args>  )  ;
```

Examples that match:
- `int (*fn)(int);`
- `void (*callback)(void);`
- `MyType (*handler)(int, double);`

Examples that do **NOT** match (UNSUPPORTED_FEATURE warning, struct skipped):
- `int (*arr[10])(int);` — array of function pointers
- `int (*(*fn)(int))(double);` — function pointer returning function pointer
- `std::function<int(int)> fn;` — template type, handled by stdlib heuristic instead

On match: field is recorded with `kind: "pointer"`, size/alignment of `POINTER` for the platform.

## Stage 4: Type resolution

Defer to [ADR-0005](0005-custom-types-strategy.md). The parser passes the extracted base-type token to the TypeResolver and records the resulting size/alignment + the `kind` indicating which path resolved it.

## Decision matrix (full)

| # | Construct | Outcome | Diagnostic |
|---|---|---|---|
| 1 | `struct Foo;` (forward decl) | Skip silently | — |
| 2 | `struct Foo {};` (empty body) | Emit with total_size=1, no optimization | `EMPTY_STRUCT` warning |
| 3 | `class C { … };` | Same handling as struct | — |
| 4 | `union { … };` (anonymous) | Skip | `ANONYMOUS_STRUCT` warning |
| 5 | `union Foo { … };` (named) | Skip | `UNSUPPORTED_FEATURE` warning |
| 6 | `struct A : B { … };` | Parse A's own fields; ignore base | `INHERITANCE_IGNORED` warning |
| 7 | Bitfield in struct | Mark struct, no optimization output | `BITFIELD_DETECTED` warning |
| 8 | `#pragma pack(N)` near struct | Parse, do NOT honor pack in v1 | `PRAGMA_PACK_DETECTED` warning |
| 9 | `__attribute__((packed))` / `[[gnu::packed]]` | Same | `PACKED_ATTRIBUTE_DETECTED` warning |
| 10 | Method / ctor / dtor (non-virtual) | Skip, aggregate count | `METHOD_SKIPPED` info |
| 10a | **Virtual method or virtual destructor** | Skip the method; **mark struct polymorphic** → no `optimized` emitted (vtable pointer not modeled in v1.0; see [ADR-0012](0012-feature-roadmap.md) for v1.x plan) | `VIRTUAL_METHOD_DETECTED` warning (struct-level, once) |
| 10b | Method with `override` / `final` qualifier (without explicit `virtual` on this declaration) | Same as virtual — implies an overridden virtual function | `VIRTUAL_METHOD_DETECTED` warning |
| 11 | Static field | Skip, aggregate count | `STATIC_FIELD_SKIPPED` info |
| 12 | Access specifier | Skip | — |
| 13 | Friend declaration | Skip | — |
| 14 | `using …;` in-class | Skip | — |
| 15 | `using Name = T;` (alias decl, simple T) | Add to typedef map (Stage 2) | — |
| 16 | `using Name = T;` (complex T) | Add as unresolvable | — |
| 17 | `typedef T Name;` (simple T) | Add to typedef map | — |
| 18 | `typedef T Name;` (complex T) | Add as unresolvable | — |
| 19 | `template<…>` member | Skip member | `UNSUPPORTED_FEATURE` warning |
| 20 | Nested struct/class/union with body | Recursive analyze (Q3) | `IN_FILE_CASCADE_USED` info on outer |
| 21 | Field with primitive type | Resolve | — |
| 22 | Field with pointer / reference | Resolve as POINTER | — |
| 23 | Field with array `T a[N];` | N × size(T), align(T); recurse into T | — |
| 24 | Field with stdlib type from heuristic table | Resolve | `STDLIB_HEURISTIC` warning (struct-level) |
| 25 | Field with cascade-resolved type | Resolve | `IN_FILE_CASCADE_USED` info |
| 26 | Field with annotation override | Resolve to annotation values | `ANNOTATION_OVERRIDE_USED` info |
| 27 | Field with registry-resolved type | Resolve | `REGISTRY_OVERRIDE_USED` info |
| 28 | Field with completely unknown type | Skip the **struct** (no `optimized`) | `UNKNOWN_TYPE` warning |
| 29 | Multi-declarator `int a, b, c;` | Parse all per declarator parser (Q2) | `MULTIPLE_DECL_ON_LINE` warning per line |
| 30 | Function pointer `T (*fn)(args);` | Resolve as POINTER (Q1) | — |
| 31 | Array of function pointers / nested fn ptrs | Skip struct | `UNSUPPORTED_FEATURE` warning |
| 32 | `auto`, `decltype(…)` field | Skip struct | `UNSUPPORTED_FEATURE` warning |
| 33 | Preprocessor `#…` inside struct body (Q7) | Skip struct | `UNSUPPORTED_FEATURE` warning ("preprocessor directives in struct body") |
| 34 | Brace mismatch / unterminated comment / unterminated string | Whole-file failure | `PARSE_ERROR` error |
| 35 | Multiple struct definitions same name (Q5) | First wins; subsequent → error | `PARSE_ERROR` error |

## Configuration defaults

From [ADR-0008](0008-configuration.md), parser-related defaults:

| Key | Default | Notes |
|---|---|---|
| `output.padding_percentage_threshold` | **5** (Q6) | Suggest reorder only if original padding ≥ 5% of total size |
| `variant` | `"lightweight"` | Variant A is the default; users opt into Variant B explicitly |

## Examples

### Example 1: Clean happy path
```cpp
struct Order {
    char     order_type;
    double   price;
    uint32_t quantity;
    uint64_t order_id;
};
```
✅ Parse complete. Optimizer suggests reorder. No diagnostics.

### Example 2: Typedef + stdlib + cascade
```cpp
typedef uint64_t Timestamp;

struct Position {
    int    id;
    double weight;
};

struct Trade {
    Timestamp    ts;
    std::string  symbol;
    Position     position;
    int          count;
};
```
✅ Two structs emitted. Diagnostics on `Trade`:
- `STDLIB_HEURISTIC` warning (struct-level — for `std::string`)
- `IN_FILE_CASCADE_USED` info (struct-level — for `Position`)

### Example 3: Bitfield → opt-out
```cpp
struct Flags {
    unsigned int mode  : 4;
    unsigned int dirty : 1;
    int          payload;
};
```
⚠️ `BITFIELD_DETECTED` warning. Struct emitted with `original` only; `optimized` and `bytes_saved` are `null`.

### Example 4: Inheritance
```cpp
struct Base    { int x; };
struct Derived : Base { double y; };
```
✅ `Base` parsed fully.
⚠️ `Derived` parsed with `INHERITANCE_IGNORED` warning. `optimized` omitted (incomplete model).

### Example 4a: Virtual method (correctness gate)
```cpp
struct Polymorphic {
    int x;
    virtual void process();
    int y;
};
```
⚠️ `VIRTUAL_METHOD_DETECTED` warning. Struct is recognized as polymorphic — the implicit vtable pointer is NOT modeled in v1.0, so `optimized` is omitted. Without this detection, the tool would silently report `x` at offset 0, `y` at offset 4 — both wrong (the real layout has the vtable pointer at offset 0 pushing everything down). Variant B handles this case correctly.

### Example 5: Function pointer (Q1)
```cpp
struct Handler {
    int  id;
    void (*callback)(int);
    char name[32];
};
```
✅ All three fields parsed. `callback` recognized as POINTER. No diagnostics.

### Example 6: Multi-declarator with pointer-binding (Q2 + footgun)
```cpp
struct V { int* a, b, c; };
```
⚠️ `MULTIPLE_DECL_ON_LINE` warning.
Result: `a` is POINTER (8 bytes), `b` and `c` are INT (4 bytes each). The C/C++ binding rule is honored.

### Example 7: Preprocessor inside body (Q7)
```cpp
struct S {
    int a;
#ifdef DEBUG
    int debug_data;
#endif
    double b;
};
```
⚠️ `UNSUPPORTED_FEATURE` warning. Struct skipped — no `original`, no `optimized`. (Variant B will resolve correctly.)

### Example 8: Nested type (Q3)
```cpp
struct Outer {
    struct Inner { int x; double y; } inner;
    int z;
};
```
✅ `Inner` emitted as own top-level struct (qualified name `Outer::Inner`).
✅ `Outer` emitted with `inner` resolved via cascade. `IN_FILE_CASCADE_USED` info.

### Example 9: Duplicate struct names (Q5)
```cpp
struct Foo { int x; };
struct Foo { int y; };
```
✅ First `Foo` parsed normally.
❌ Second `Foo` → `PARSE_ERROR` error with location pointing at the second definition. First result is preserved in output.

### Example 10: Annotation override
```cpp
struct CustomStruct {
    int basic_field;
    // @struct-align: size=16 align=8
    OpaqueType  blob;
    char        flag;
};
```
✅ `blob` resolved via annotation (size=16, align=8). `ANNOTATION_OVERRIDE_USED` info.

### Example 11: Edge — declarator with array and pointer mix
```cpp
struct Mix {
    int  a[10];
    int* p;
    int  c;
};
```
✅ All three fields parsed: array of 10 ints (40 B, align 4), pointer (8/4 B per platform), int (4 B).

### Example 12: Edge — string literal containing brace (Stage 1 robustness)
```cpp
struct S {
    const char* msg = "hello { world";
    int x;
};
```
✅ The `{` inside the string does not break brace balancing — Stage 1 strips the literal before Stage 2 runs.

## Implementation rules for the Developer

1. **Stage 1 is non-negotiable.** Never run regex on raw source. Comment/literal stripping must precede everything else.
2. Stages are **independently testable** — each takes a well-defined input and produces a well-defined output. Unit tests at each stage.
3. The decision matrix is the **test specification**. For every row, at least one fixture under `test/fixtures/parser/` proves the expected behavior.
4. **Diagnostic deduplication** is enforced at the AnalysisResult level (per [ADR-0007](0007-error-handling.md)).
5. **Aggregated info codes** (METHOD_SKIPPED, STATIC_FIELD_SKIPPED, IN_FILE_CASCADE_USED, ANNOTATION_OVERRIDE_USED, REGISTRY_OVERRIDE_USED) emit at most once per struct, with the count or list in the `message` field.
6. **All regular expressions live in a single header** (`src/parser/lightweight_grammar.hpp`) — easy review, easy testing, single source of truth.
7. **Performance budgets:**
   - **Stage-level (parser only):** parse 1 KB of source in ≤ 5 ms on a modern laptop. Internal target for parser optimization.
   - **End-to-end (user-facing):** parse → resolve → optimize → JSON serialize for a typical 5 KB source file in ≤ 20 ms. This is the latency the VSCode extension experiences for real-time analysis on every keystroke.
   - Both budgets are measured by a benchmark in `test/bench/` and gated in CI; regressions > 10% versus the `main` baseline fail the build.
8. **Structs emitted in source order** in `AnalysisResult.structs`. Stable ordering supports diff-friendly tests.

## Test fixture format

Each parser-test scenario lives as a directory under `test/fixtures/parser/<case_name>/`:

```
test/fixtures/parser/
├── empty_struct/
│   ├── input.hpp
│   └── expected.json
├── bitfield_skipped/
│   ├── input.hpp
│   └── expected.json
├── nested_cascade/
│   ├── input.hpp
│   └── expected.json
└── …
```

- **`input.hpp`** — exact C++ source the parser receives (no preprocessing).
- **`expected.json`** — the full `AnalysisResult` JSON the parser must produce, conforming to [ADR-0003](0003-json-schema.md).
- A test runner walks `test/fixtures/parser/`, parses each `input.hpp`, serializes the result, and compares against `expected.json`. Any mismatch fails the test with a structured diff.
- **Updating expected output** is deliberate; never auto-generated by the runner. Each fixture change in `expected.json` is reviewed in the PR.

For platform-divergent fixtures ([ADR-0013](0013-platform-test-coverage.md)): use `expected.<platform>.json` per-platform, e.g., `expected.linux.json`, `expected.windows.json`, `expected.x86_32.json`. The runner picks the matching file based on the `TargetPlatform` parameter under test. If only `expected.json` exists (no per-platform override), the test runs with the same expected output for all three platforms (Category A — platform-invariant).

## What this does NOT cover (deferred)

| Feature | Rationale |
|---|---|
| Templates with non-trivial instantiation (e.g., `MyContainer<MyAllocator>`) | Variant B handles correctly; Variant A skips with UNKNOWN_TYPE |
| `#include` resolution | Out of scope — Variant A sees only one file. Cross-file types → cascade fails → UNKNOWN_TYPE |
| Honoring `#pragma pack` in layout calculation | Detected and warned; not modeled. Future ADR if requested. |
| Bitfield layout | Detected and warned; not modeled. Future ADR. |
| Vtable pointers / inheritance layout | Detected and warned; not modeled in v1.0. See [ADR-0012](0012-feature-roadmap.md) — vtable modeling is scheduled for v1.x, full inheritance for v1.x (single) / v2.0 (multiple). |
| Union layout | Detected and warned; not modeled. Future ADR. |
| Member templates | UNSUPPORTED_FEATURE |
| `auto` / `decltype(…)` fields | UNSUPPORTED_FEATURE |
| Trigraphs / digraphs | Not handled; rare in modern C++ |
| Macro expansion | Not done — see Q7 |

## References
- [ADR-0001](0001-wasm-integration.md) — Variant A runs in WASM (size/perf budget)
- [ADR-0003](0003-json-schema.md) — Diagnostic codes used here
- [ADR-0005](0005-custom-types-strategy.md) — Type resolution ladder (Stage 4)
- [ADR-0006](0006-logging.md) — LOG_TRACE for ambiguous skips
- [ADR-0007](0007-error-handling.md) — AnalysisResult shape
- [ADR-0008](0008-configuration.md) — `padding_percentage_threshold` default
- [TASK_4.md](../../TASK_4.md) — original parser sketch
