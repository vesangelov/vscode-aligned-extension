# ADR-0007: Error handling philosophy — "errors are data"

**Status:** Accepted
**Date:** 2026-04-30
**Decision-maker:** Architect (with project owner)

## Context

The current code base is inconsistent:
- [src/core/types.hpp:195](../../src/core/types.hpp#L195) throws `std::invalid_argument` for unknown `PrimitiveType`.
- [main.cpp](../../main.cpp) uses `assert` for sanity checks.
- Tests rely on gtest macros.

The domain is **error-rich**: parsing a real-world C++ header routinely produces multiple warnings (unknown types, bitfields, packed attributes, …). A model where each warning is a thrown exception fights the natural shape of the work.

WASM exception support adds ~10–15 KB of binary size (per [ADR-0001](0001-wasm-integration.md)) and nontrivial runtime cost. C++20 has no `std::expected` (that's C++23).

## Decision

Adopt **"errors are data"** as the core philosophy:

> Public core APIs **always succeed at the type level**. They return an `AnalysisResult` that contains both the produced data **and** any diagnostics accumulated along the way. Exceptions are reserved for programmer bugs and catastrophic system failures — not for normal failure modes of user input.

This aligns directly with the JSON output structure of [ADR-0003](0003-json-schema.md): the on-the-wire shape mirrors the in-memory shape.

## Categorization

| Situation | Mechanism |
|---|---|
| **Bad user input** (unknown type, malformed annotation, unsupported feature) | Append `Diagnostic` to `warnings[]` or `errors[]`; return partial result. **Never throw.** |
| **Missing optional resource** (no `compile_commands.json`, no project config) | Append `Diagnostic` (info or warning) and continue with degraded behavior. |
| **Programmer bug** (broken invariant, OOB access, impossible enum value, contract violation) | `assert` in debug; `throw std::logic_error` in release. **Should never fire in well-tested code.** |
| **System failure** (OOM, IO error after all retries) | Allow `std::bad_alloc` / `std::ios_base::failure` to propagate to the boundary. The CLI/WASM layer catches it and reports as `INTERNAL_ERROR` / `IO_ERROR` Diagnostic in the final output. |
| **Cancelled operation** (user stopped analysis, timeout) | Return `AnalysisResult` with `errors[]` containing `TIMEOUT` Diagnostic. Don't throw. |

## Result-shaped types

Every public core function that performs user-input-driven work returns one of these:

```cpp
struct AnalysisResult {
    std::vector<StructAnalysis> structs;
    std::vector<Diagnostic>     warnings;
    std::vector<Diagnostic>     errors;
};

struct LayoutResult {
    StructLayout            layout;
    std::vector<Diagnostic> warnings;
    std::vector<Diagnostic> errors;
};

struct OptimizationResult {
    StructLayout            original;
    StructLayout            optimized;
    std::vector<FieldInfo>  optimized_fields;
    std::size_t             bytes_saved;
    bool                    is_already_optimal;
    std::vector<Diagnostic> warnings;
    std::vector<Diagnostic> errors;
};
```

Convention: **`errors.empty()` is the success predicate**, not a return code or boolean. `warnings` are non-fatal observations.

A function may produce a `LayoutResult` with `errors.size() > 0` and a partially-populated `layout` — the contract is that the layout, where present, is internally consistent for what was processed.

## Pure-function helpers (no diagnostics needed)

Trivial pure helpers — `paddingPercentage`, `toString(PrimitiveType)`, `getTypeInfo` for primitives — have **preconditions** instead of result types. Violating a precondition is a programmer bug, not user input.

```cpp
constexpr TypeInfo getTypeInfo(PrimitiveType type, TargetPlatform platform) {
    // Precondition: type is one of the primitive enumerators (NOT CUSTOM_TYPE).
    // CUSTOM_TYPE has no intrinsic size; the caller must use TypeResolver
    // (see ADR-0005) for non-primitive types.
    assert(type != PrimitiveType::CUSTOM_TYPE);
    // ...
}
```

In release builds, a precondition violation throws `std::logic_error` (escalates loudly) — never silently returns garbage.

## Migration of existing code

| File | Current behavior | Target behavior |
|---|---|---|
| [src/core/types.hpp:194-196](../../src/core/types.hpp#L194-L196) | `default: throw std::invalid_argument(...)` | `assert(false && "invalid PrimitiveType");` followed by `STRUCT_ALIGN_UNREACHABLE();` — see "Portable utilities" below. Document the precondition in the function header. |
| [main.cpp](../../main.cpp) (sanity asserts) | Bare `assert` in CLI | Replace with proper CLI argument parsing; failures map to Diagnostic + non-zero exit code. The current `main.cpp` is a sanity script; will be replaced per [ADR-0002](0002-file-structure.md) → `src/cli/main.cpp`. |
| [src/core/optimizer.hpp](../../src/core/optimizer.hpp) | `OptimizationResult` already exists | Add `warnings` and `errors` fields; current call sites unchanged. |
| [src/core/layout_engine.hpp](../../src/core/layout_engine.hpp) | `computeLayout` returns `StructLayout` | **Two options for the Developer:**<br>① Keep `computeLayout` pure (no diagnostics emitted from it) — the parser and optimizer wrap it.<br>② Change return to `LayoutResult`.<br>**Recommendation: ①** — `computeLayout` is a pure mechanical transform on already-validated `FieldInfo`. Diagnostics belong upstream (parser/resolver). |

## Portable utilities

Define in `src/core/portability.hpp` (header-only):

```cpp
// Hint to the optimizer that this point is unreachable. Used after assert(false)
// in switch defaults / impossible-enum-value paths, so release builds get tight
// codegen without UB warnings. Portable across GCC, Clang, and MSVC.
#if defined(__GNUC__) || defined(__clang__)
  #define STRUCT_ALIGN_UNREACHABLE() __builtin_unreachable()
#elif defined(_MSC_VER)
  #define STRUCT_ALIGN_UNREACHABLE() __assume(0)
#else
  #define STRUCT_ALIGN_UNREACHABLE() ((void)0)
#endif
```

When the project migrates to C++23, replace with `std::unreachable()` and delete this macro.

## Diagnostic accumulation rules

1. **Pipeline composition:** when one stage calls another, it appends the inner result's diagnostics to its own — never silently swallows them.
2. **Deduplication:** identical Diagnostics (same `code` + `location` + `struct_name` + `field_name`) are emitted **once**. Implement via a hash-set check at append time.
3. **Ordering:** diagnostics ordered by source location (file → line → column), then by code. Stable order makes test fixtures reliable.
4. **`info` codes capped:** at most one `info` per `code` per struct (see [ADR-0003](0003-json-schema.md)).

## Boundary handling (CLI / WASM bindings)

The CLI / WASM binding layer is the **only** place where exceptions are caught and converted to Diagnostics:

```cpp
// Pseudocode in src/cli/main.cpp:
try {
    auto result = parseAndAnalyze(input, opts);
    writeJson(result);
    return result.errors.empty() ? 0 : 1;
} catch (const std::bad_alloc&) {
    writeJsonWithError("INTERNAL_ERROR", "Out of memory");
    return 1;
} catch (const std::logic_error& e) {
    writeJsonWithError("INTERNAL_ERROR", e.what());
    return 1;
} catch (const std::exception& e) {
    writeJsonWithError("INTERNAL_ERROR", e.what());
    return 1;
} catch (...) {
    // Defensive — third-party libraries may throw non-std types
    writeJsonWithError("INTERNAL_ERROR", "Unknown exception type at boundary");
    return 1;
}
```

Inside the core, **catch is forbidden** unless catching to immediately convert into a Diagnostic with full context.

## Consequences

- WASM size benefits: fewer throw paths → exception tables shrink. Real measured impact will be tracked in CI (size budget gate).
- Tests verify by inspecting `result.errors[i].code`, never by `EXPECT_THROW(...)`. More expressive and stable.
- Partial success becomes a first-class concept: a file with three good structs and one with `UNKNOWN_TYPE` reports all three correctly + one warning.
- `getTypeInfo`'s contract becomes precondition-based — calling with `CUSTOM_TYPE` is a bug, not a runtime check. Clear separation of "this is core's job" vs. "the resolver's job."

## What this does NOT decide

- Whether to introduce a `tl::expected` polyfill in the future. Current AnalysisResult-style structs cover all needs without it. Revisit only if a real call site emerges where they're awkward.
- Diagnostic localization — see [ADR-0009](0009-i18n.md).

## References
- [ADR-0003](0003-json-schema.md) — Diagnostic structure and codes
- [ADR-0005](0005-custom-types-strategy.md) — TypeResolver pipeline
- [ADR-0006](0006-logging.md) — Logger vs Diagnostic distinction
