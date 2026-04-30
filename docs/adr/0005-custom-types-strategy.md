# ADR-0005: Strategy for handling user-defined / non-primitive types

**Status:** Accepted
**Date:** 2026-04-30
**Decision-maker:** Architect (with project owner)

## Context

Real C++ code rarely consists only of primitive fields. Structs contain user-defined types, stdlib types, enums, fixed arrays, and pointers to non-primitive types. The current `PrimitiveType::CUSTOM_TYPE` enum value exists ([src/core/types.hpp](../../src/core/types.hpp)) but no mechanism resolves the size or alignment of a custom type from source.

Without a strategy, Variant A produces silently wrong results on any non-trivial real input — a tool that lies is worse than no tool.

## Constraints

- **Variant A** runs in WASM, no compiler frontend, no FS access. It must work with what's in the parsed source string.
- **Variant B** ([ADR-0004](0004-libclang-variant-b.md)) has a real C++ frontend and resolves all types accurately.
- The two variants must produce JSON conforming to the same schema ([ADR-0003](0003-json-schema.md)).

## Options considered

| Option | Description | Verdict |
|---|---|---|
| **A. Skip + warn** | Unknown type → skip the whole struct, emit `UNKNOWN_TYPE` warning | Necessary fallback, insufficient on its own |
| **B. Manual annotations** | Inline comment overrides: `// @struct-align: size=4 align=4` | Useful escape hatch |
| **C. Built-in heuristics** | Hardcoded sizes for common stdlib types per platform | High value, low effort, but lies if user has custom STL |
| **D. Type registry config** | `struct-align.config.json` mapping custom types → `{size, align}` | Flexible, no source pollution |
| **E. In-file cascade** | If `MyStruct` is defined in the same file, recursively analyze it | Natural for nested user-defined types |
| **F. Defer to Variant B** | Variant A doesn't try; user runs Variant B for accuracy | Honest fallback |

## Decision

**Layered strategy** — resolve through the cheapest mechanism that has a confident answer; fall back through more expensive ones; warn-and-skip when none apply.

### Resolution pipeline (Variant A)

For each field type encountered:

```
┌─ 1. Primitive type table  ───────────┐
│   "int", "double", "uint64_t", …    │  ✅ resolve → size/align from getTypeInfo
└──────────────────────────────────────┘
            │ not found
            ▼
┌─ 2. Pointer / reference  ────────────┐
│   T*, T&                            │  ✅ resolve → POINTER size/align
└──────────────────────────────────────┘
            │ not pointer
            ▼
┌─ 3. Fixed array  ────────────────────┐
│   T[N]                              │  ✅ resolve → N × size_of(T), align_of(T)
└──────────────────────────────────────┘  (recursive into T)
            │ not array
            ▼
┌─ 4. Inline annotation override  ─────┐
│   // @struct-align: size=8 align=4  │  ✅ resolve → user-provided
└──────────────────────────────────────┘
            │ no annotation
            ▼
┌─ 5. Stdlib heuristic table  ─────────┐
│   std::string, std::vector<T>, …    │  ✅ resolve → built-in per platform
└──────────────────────────────────────┘
            │ not stdlib
            ▼
┌─ 6. In-file cascade  ────────────────┐
│   MyStruct defined earlier in file  │  ✅ resolve → recursive analysis
└──────────────────────────────────────┘
            │ not found
            ▼
┌─ 7. Type registry config  ───────────┐
│   struct-align.config.json          │  ✅ resolve → user-provided
└──────────────────────────────────────┘
            │ not in registry
            ▼
┌─ 8. Skip + warn  ────────────────────┐
│   UNKNOWN_TYPE warning               │  ⚠️ struct excluded from suggestions
└──────────────────────────────────────┘
```

In Variant B, layers 1–6 collapse into a single libclang call; layers 7–8 still apply for cases libclang itself cannot resolve (rare).

### Stdlib heuristic table (initial set)

Sizes are platform-dependent. Values below are for `x86_64-linux` with **libstdc++**. Equivalent columns for `x86_64-linux` libc++ (rare), `x86_64-macos` libc++ (default), `x86_64-windows` MSVC STL, and `x86_32` are required and live next to this table in `src/core/stdlib_types.hpp`.

| Type | size (libstdc++ x64) | alignment | Notes |
|---|---|---|---|
| `std::string` | 32 | 8 | SSO buffer + ptr + size + capacity. libc++: 24, MSVC: 32. |
| `std::string_view` | 16 | 8 | ptr + size — same across all stdlibs. |
| `std::vector<T>` | 24 | 8 | three pointers. T-independent for sizing. |
| `std::array<T, N>` | N × sizeof(T) | alignof(T) | recurse into T |
| `std::shared_ptr<T>` | 16 | 8 | data ptr + control block ptr |
| `std::unique_ptr<T>` | 8 | 8 | one pointer (default deleter only) |
| `std::weak_ptr<T>` | 16 | 8 | data ptr + control block ptr |
| `std::optional<T>` | round_up(sizeof(T) + 1, alignof(T)) | alignof(T) | recurse into T; tag byte may overlap padding |
| `std::pair<T, U>` | layout-of {T, U} | max(alignof(T), alignof(U)) | delegate to layout engine |
| `std::tuple<T...>` | layout-of {T...} | max(alignof(T_i)) | delegate to layout engine; libstdc++ stores in declared order, libc++ reverses — flag with note |
| `std::map<K, V>` | 48 | 8 | _Rb_tree: node count + sentinel header (4 ptrs) + EBO comparator. libc++: similar; MSVC: 24 (different layout). |
| `std::unordered_map<K, V>` | 56 | 8 | bucket array ptr + before-begin + element count + max load factor (float) + rehash policy. Variation across stdlibs is significant — verify per platform. |
| `std::set<K>` | 48 | 8 | same _Rb_tree backbone as `std::map` |
| `std::unordered_set<K>` | 56 | 8 | same hashtable backbone as `std::unordered_map` |
| `std::function<R(Args...)>` | 32 | 8 | small-object buffer + invoker + manager fn ptrs |
| `std::variant<T...>` | round_up(max(sizeof(T_i)), max(alignof(T_i))) + index_byte | max(alignof(T_i)) | recurse into all T_i; index storage is 1/2/4/8 bytes depending on number of alternatives — chosen by stdlib, libstdc++ uses smallest fitting |
| `std::deque<T>` | 80 | 8 | libstdc++: map ptr + map size + 2 iterators (each 32 B). Highly stdlib-specific — flag as approximate. |
| `std::list<T>` | 24 | 8 | sentinel node ptr × 2 + size |

Resolution rules:

1. **Container types** (`vector`, `list`, `deque`, `map`, …) are sized regardless of `T` — only `T` for sized-by-value types like `array`, `pair`, `tuple`, `optional`, `variant`.
2. **Recursion budget:** maximum 16 levels deep. Beyond that → emit `UNKNOWN_TYPE` to avoid infinite recursion on pathological templates.
3. **Always emit `STDLIB_HEURISTIC` when this table resolves a field**, regardless of which platform/stdlib was selected. Reason: Variant A cannot detect which stdlib implementation produced the user's binary (libstdc++ vs libc++ vs MSVC STL). The `stdlib_impl` config option ([ADR-0008](0008-configuration.md)) lets the user select which lookup column to use; the warning is independent of that choice — its purpose is to inform consumers that the result depends on stdlib choice.
   - **High-variance types** (`std::string`, `std::map`, `std::unordered_map`, `std::deque`, `std::tuple`) — where size differs by ≥ 8 bytes between stdlibs — get a stronger message: "value depends critically on stdlib implementation; verify against your compiled binary."
4. **Variant B (libclang) ignores this table entirely** — it has the real `clang_Type_getSizeOf`. Table is purely a Variant A approximation.

This table is **explicitly best-effort** and any field resolved through it triggers a `STDLIB_HEURISTIC` warning (struct-level, deduplicated) so the user knows the result depends on their stdlib.

### Inline annotation grammar

```cpp
struct Order {
    // @struct-align: size=24 align=8
    MyOpaqueType data;
};
```

- One annotation per field, on the line immediately preceding the field.
- Numeric values only (no expressions).
- Both `size` and `align` are required.
- Grammar: `// @struct-align: size=<int> align=<int>` (whitespace flexible).

### Type registry config grammar

File: `struct-align.config.json` in the project root (or specified by `--config <path>`).

```json
{
  "schema_version": "1.0.0",
  "platform": "x86_64-linux",
  "types": {
    "MyOpaqueType":      { "size": 24, "align": 8 },
    "trading::OrderId":  { "size": 16, "align": 8 },
    "fixed_string<64>":  { "size": 64, "align": 1 }
  }
}
```

- Fully-qualified names supported.
- Glob patterns (e.g., `fixed_string<*>`) → consider for v2; not in MVP.
- The config is loaded once per CLI invocation; cached in the WASM module's session.

## Consequences & implementation rules for the Developer

1. Add a `TypeResolver` class in `src/core/` (or `src/parser/`) that owns the resolution pipeline. Both parsers call into it.
2. Field kinds in JSON output ([ADR-0003](0003-json-schema.md)) reflect the resolution path used: `primitive`, `pointer`, `array`, `bitfield`, `custom-annotated`, `custom-stdlib`, `custom-cascade`, `custom-registry`. Helps the user trust the result.
3. When a struct contains any field resolved by stdlib heuristic, emit `STDLIB_HEURISTIC` warning at the struct level (not per field — keeps output readable).
4. When a struct has any unresolved field, **do not** emit `optimized` / `bytes_saved` — set them to `null` and emit `UNKNOWN_TYPE` warning. Suggesting reorders based on incomplete data is dangerous.
5. The annotation parser must tolerate lines with mixed spacing and is the only place regex is acceptable in core.
6. The stdlib table lives in code (`src/core/stdlib_types.hpp`) — not in config — so it's available offline and identical for every user.

## What this does NOT cover (deferred)

- **Templates with non-trivial parameters** (e.g., `MyContainer<int, MyAllocator>`) — Variant A: skip; Variant B: libclang resolves.
- **Unions** — `UNSUPPORTED_FEATURE` warning until explicitly tackled.
- **Inheritance / vtables** — same as above.
- **`#pragma pack`** — emit warning; do not attempt to honor it in MVP.

These belong in their own future ADRs as they get prioritized.

## References
- [ADR-0003](0003-json-schema.md) — JSON output (warning codes)
- [ADR-0004](0004-libclang-variant-b.md) — Variant B
- [src/core/types.hpp](../../src/core/types.hpp) — current `PrimitiveType` enum
