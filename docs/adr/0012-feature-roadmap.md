# ADR-0012: Feature roadmap for detect-but-not-model constructs

**Status:** Accepted
**Date:** 2026-04-30
**Decision-maker:** Architect (with project owner)

## Context

[ADR-0010](0010-parser-spec.md) defines a long list of C++ constructs that Variant A *detects* but does not *model* in its layout calculations: bitfields, inheritance, `#pragma pack`, packed attributes, unions, and others. Each emits a Diagnostic and the affected struct is excluded from optimization.

This is the safe MVP behavior — we never lie about layout — but it leaves real-world coverage gaps. Without an explicit roadmap, two things happen:
1. Users hit a wall on common constructs and assume the tool is broken.
2. The development team has no shared understanding of which gaps close when, leading to scope creep or premature complexity.

This ADR commits to a four-bucket roadmap that separates **what ships in MVP**, **what's a small-PR follow-up after MVP**, **what requires architectural rework**, and **what's structurally impossible in regex-based parsing**.

## Decision

Each detect-but-not-model construct is assigned to one of four buckets:

- **v1.0 (MVP)** — the contract from ADR-0001 through ADR-0011. Everything else stays "detect + warn."
- **v1.x (post-MVP, 1–3 months)** — bounded enhancements that don't refactor the core model. Each is a single small PR.
- **v2.0 (6+ months out)** — features requiring core algorithm changes or scope expansion.
- **Variant B only forever** — constructs structurally impossible to handle without semantic analysis.

## Roadmap matrix

Across both Variant A and Variant B, mapped to release.

| Feature | A v1.0 | A v1.x | A v2.0 | B v1.0 |
|---|---|---|---|---|
| **Bitfields — detect + warn** | ✅ | — | — | ✅ |
| **Bitfields — model struct total size** | — | ✅ | — | ✅ (free) |
| **Bitfields — optimize ordering** | — | — | ✅ | ✅ |
| **Single inheritance, non-virtual base — detect + warn** | ✅ | — | — | ✅ |
| **Single inheritance, non-virtual base — model layout** | — | ✅ | — | ✅ |
| **Multiple inheritance — detect + warn** | ✅ | — | — | ✅ |
| **Multiple inheritance — model layout** | — | — | ✅ | ✅ |
| **Virtual inheritance** | detect + warn | — | model | ✅ |
| **Virtual methods (vtable ptr) — detect + warn** | ✅ (added — see ADR-0010 update) | — | — | ✅ |
| **Virtual methods — model vtable pointer (+8 B at offset 0)** | — | ✅ | — | ✅ |
| **`#pragma pack` — detect + warn** | ✅ | — | — | ✅ |
| **`#pragma pack` — honor in size; suppress reorder** | — | ✅ | — | ✅ |
| **`#pragma pack` push/pop semantics** | — | — | ✅ | ✅ |
| **`__attribute__((packed))` / `[[gnu::packed]]` — detect + warn** | ✅ | — | — | ✅ |
| **`__attribute__((packed))` — honor in size; suppress reorder** | — | ✅ | — | ✅ |
| **Unions (named + anonymous) — detect + skip** | ✅ | — | — | ✅ |
| **Unions — model size = max, align = max; no optimization** | — | ✅ | — | ✅ |
| **`[[no_unique_address]]` — detect + warn** | — | ✅ | — | ✅ |
| **`[[no_unique_address]]` — model conditional overlap** | — | — | ✅ | ✅ |
| **Empty Base Optimization** | — | — | ✅ (with inheritance v2) | ✅ |
| **Templates with non-trivial parameters** | ❌ | ❌ | ❌ | ✅ |
| **`#include` resolution** | ❌ | ❌ | ❌ | ✅ |
| **Macro expansion** | ❌ | ❌ | ❌ | ✅ |
| **Trigraphs / digraphs** | ❌ | ❌ | ❌ | ✅ |

Legend: ✅ supported · ❌ never planned · "detect + warn" = construct surfaces a Diagnostic, struct excluded from optimization.

## Per-feature notes

### Bitfields

Why staged in three steps:
- **v1.0**: detect + warn (already in ADR-0010). Safe baseline.
- **v1.x**: total size modeling. The struct's overall size is reportable (useful for "how big is this?" question) without claiming optimization knowledge.
- **v2.0**: optimization — requires ABI-aware grouping (System V packs right-to-left within a unit; MSVC packs left-to-right; new units allocated on type/size change). This is its own sub-algorithm.

### Inheritance

Single non-virtual inheritance is the common real-world case. v1.x models it via the in-file cascade ([ADR-0005](0005-custom-types-strategy.md)) — the base struct is analyzed first, then derived's layout starts at offset `sizeof(Base)` (rounded for alignment).

Multiple/virtual inheritance and EBO require non-linear field placement and base-class merging. v2.0 territory — these change the layout algorithm fundamentally.

**v1.x implementation status (shipped):**

- `ScopeInfo::bases` (Variant A) and `StructData::bases` (Variant B) capture every base's name + `is_virtual` flag at parse time.
- The pipeline synthesises a pinned `__base` field at offset 0 carrying the base's size + alignment. Variant A reads those from the in-file cascade; Variant B reads them straight from libclang's `clang_Type_getSizeOf` on the base spec cursor.
- The optimizer's `is_pinned` mechanism (introduced for the vtable feature) is reused unchanged — base, then vtable (when both apply, currently mutually-exclusive per the table below), then alignment-sorted own fields.
- Three buckets, three diagnostic codes:
  | Case | Outcome | Diagnostic |
  |---|---|---|
  | Single non-virtual base, base resolvable, derived NOT polymorphic | **Modeled**: `__base` field, optimisation enabled | (silent — JSON `kind: "base"` is the signal) |
  | Single non-virtual base, base NOT resolvable (cascade miss in Variant A) | Excluded from optimisation | `INHERITANCE_UNRESOLVABLE` |
  | Multiple inheritance, virtual inheritance, or polymorphism + inheritance | Excluded from optimisation | `INHERITANCE_UNSUPPORTED` |
- The "polymorphism + inheritance" combo is deferred because the C++ ABI rules for where the vtable lands relative to the base subobject (replace vs. add) are themselves a sub-algorithm.

### Virtual methods (vtable pointer)

This was a **correctness gap** in the v1.0 plan: the original ADR-0010 silently skipped all methods, including virtual ones, and produced layouts that ignored the implicit vtable pointer. Detection was promoted into v1.0 as a critical fix.

- **v1.0**: `virtual` keyword on any method → emit `VIRTUAL_METHOD_DETECTED` warning, struct excluded from optimization. Honest model: we know the layout is wrong; we say so.
- **v1.x** *(shipped)*: model the vtable pointer — `pointer-size` bytes at offset 0, alignment matches pointer alignment. Implementation:
  - Both Variant A (lightweight) and Variant B (libclang) synthesise a `__vtable_ptr` field for polymorphic structs and prepend it to the field list before layout/optimization runs.
  - `FieldInfo::is_pinned` flag tells the optimizer "this field stays at its original-order position." Multiple pinned fields keep their relative order (forward-compatible with the single-inheritance feature below).
  - The emitted layout reports the synthetic field with `kind: "vtable"` so JSON consumers can render it distinctly from real fields.
  - `is_polymorphic` is no longer in the optimization-exclude list — polymorphic structs get full reorder suggestions like any other struct, with the vtable pinned to offset 0.
  - `VIRTUAL_METHOD_DETECTED` warning text updated to reflect that the vtable IS now modeled.

### `#pragma pack` and packed attribute

Both behave identically from a layout perspective: alignment is capped (typically at 1 or N).

**Critical roadmap rule:** even when v1.x can compute the correct size for a packed struct, **we never suggest reordering**. Reordering changes the wire format / ABI; users who explicitly chose packing did so for serialization, hardware, or interop reasons. Suggesting they shuffle fields would be actively harmful.

In v1.x:
- Pack-affected structs report correct `original.total_size`.
- `optimized` and `bytes_saved` are `null`.
- A `STRUCT_PACKING_ENFORCED` info Diagnostic explains why we didn't suggest reorder. (New code added at v1.x time, not v1.0.)

### Unions

**Critical roadmap rule:** unions are **never optimized**. Members occupy the same storage region; there is nothing to reorder. The optimizer sees a union and emits `original` only — `optimized` is `null`.

v1.x adds correct size/alignment reporting. The model is trivial:
- `total_size = max(sizeof(member_i))` rounded up to total_alignment
- `total_alignment = max(alignof(member_i))`
- `total_padding = total_size - max_member_size` (trailing only)

### `[[no_unique_address]]`

C++20 feature; rare in practice but legal in source we'll see. v1.x detects and warns. v2.0 models the conditional overlap (same alignment slot reused for empty members).

### Variant-B-only forever

These four constructs require either semantic information (templates), a preprocessor (macros, includes), or historical lexical features (trigraphs) that a regex/string-based parser fundamentally cannot reproduce:

| Construct | Why structurally impossible in Variant A |
|---|---|
| Templates with non-trivial parameters | Instantiation requires the type system; `MyContainer<MyAllocator>` size depends on which `MyAllocator` |
| `#include` resolution | Variant A reads one file; cross-file types require parsing every transitive header |
| Macro expansion | Macros change tokens before parsing; no honest way to handle without a preprocessor |
| Trigraphs / digraphs | Pre-C++17 lexical encoding; libclang handles, regex would need a separate decoding pass that's not worth implementing |

For these, Variant A always emits `UNKNOWN_TYPE` or `UNSUPPORTED_FEATURE`. Documentation directs the user to Variant B for accurate analysis.

## v1.x release planning

v1.x features ship **one per PR**, each:
- Independent of the others.
- Behind a CMake / runtime opt-in if the change is non-trivial in size or risk.
- Accompanied by fixture tests demonstrating the new behavior.
- Documented in CHANGELOG.md (to be created at v1.0 release time).

Suggested order (by value/effort ratio, highest first):

1. **Virtual methods — model vtable pointer** (highest value: closes a correctness gap for any polymorphic code; small effort)
2. **Single inheritance — model layout** (high value: very common; cascade infra already exists)
3. **Unions — model size/alignment** (medium value: useful but no optimization gain; small effort)
4. **Packed/`#pragma pack` — honor for size** (medium value: helps fintech/embedded reporting; medium effort due to stack tracking)
5. **Bitfields — total size modeling** (medium value: helps reporting only; medium effort)
6. **`[[no_unique_address]]` — detect + warn** (low value: rare; trivial effort)

The team can re-prioritize based on user feedback after v1.0 launch.

## v2.0 trigger

v2.0 is reached when one of:
- Multiple inheritance support is required (e.g., a paying customer's codebase blocks adoption).
- Bitfield optimization is required (e.g., a partner needs it).
- Enough v1.x changes have accumulated that core refactoring becomes net cheaper than further patching.

Each v2.0 feature gets its own ADR before implementation.

## What this does NOT decide

- **Concrete release dates.** v1.0 ships when ADRs 0001–0011 are implemented and CI is green. v1.x cadence depends on adoption and feedback. v2.0 is post-product-market-fit.
- **Marketing positioning** of Variant A vs Variant B. Suggested framing for the README: "Variant A for instant feedback while you type; Variant B for definitive analysis on save." Refine when README is authored.
- **Backward compatibility on output schema** as v1.x ships. Each new Diagnostic code is additive (per [ADR-0003](0003-json-schema.md) versioning); modeling changes that affect `total_size` for previously-skipped structs are NOT considered breaking, since those structs previously emitted `null` optimization data.

## Pre-emptive ADR slots

When v1.x features ship, expect one ADR per non-trivial feature. Reserved slots:

- ADR-0014: vtable pointer modeling (Variant A v1.x)
- ADR-0015: single-inheritance layout (Variant A v1.x)
- ADR-0016: union size/alignment modeling
- ADR-0017: pragma-pack-aware sizing
- ADR-0018: bitfield total-size modeling
- ADR-0019+: as v2.0 features land

These slots are reserved; the actual content is written at implementation time.

(ADR-0013 was used for platform-parameterized test coverage.)

## References
- [ADR-0001](0001-wasm-integration.md) — Variant A's home (WASM)
- [ADR-0003](0003-json-schema.md) — Diagnostic codes and additivity rule
- [ADR-0004](0004-libclang-variant-b.md) — Variant B (the "complete" alternative)
- [ADR-0005](0005-custom-types-strategy.md) — in-file cascade (used by inheritance v1.x)
- [ADR-0010](0010-parser-spec.md) — what v1.0 actually does; updated alongside this ADR to add virtual method detection
