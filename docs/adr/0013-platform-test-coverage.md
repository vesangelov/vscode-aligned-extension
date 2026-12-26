# ADR-0013: Platform-parameterized test coverage

**Status:** Accepted
**Date:** 2026-04-30
**Decision-maker:** Architect (with project owner)

## Context

The existing test suite at [test/test_layout.cpp](../../test/test_layout.cpp) hardcodes `TargetPlatform::X86_64_WINDOWS` for every test. The platform-divergent code paths in [src/core/types.hpp:getTypeInfo](../../src/core/types.hpp) — covering `long`, `long double`, `size_t`, `ptrdiff_t`, and pointer types — are exercised on **only one** of the three supported platforms.

Concrete coverage gaps today:

| Type | Linux x64 | Windows x64 | x86_32 | Tested? |
|---|---|---|---|---|
| `long`, `unsigned long` | 8 / 8 | 4 / 4 | 4 / 4 | ❌ Only Windows |
| `long double` | 16 / 16 | 8 / 8 | 12 / 4 | ❌ Only Windows |
| `void*`, `size_t`, `ptrdiff_t` | 8 / 8 | 8 / 8 | 4 / 4 | ❌ Only Windows (x64 path only) |

A bug in any non-Windows-x64 branch is currently silent — would ship to users.

## Decision

All existing layout/optimizer tests are **parameterized across the three supported platforms**. Tests fall into three explicit categories with different parameterization strategies. New tests are added specifically targeting platform-divergent types.

## Test categorization

### Category A — Platform-invariant tests
Tests where the involved types (`char`, `int`, `double`, sized types like `int32_t`, `uint64_t`) have identical size/alignment on **all three** platforms. The expected values are the same regardless of platform.

**Strategy:** still run on all three platforms via `TEST_P`, but with one expected-value set. Confirms that the layout engine itself doesn't accidentally inject platform-conditional behavior on platform-invariant input.

**Examples (already exist, need parameterization):**
- BadOrder / GoodOrder (`char`, `double`, `int`)
- AllSameAlignment_NoPadding (`int` only)
- SingleField_NoPadding (`int` only)

### Category B — Platform-divergent tests
Tests with fields whose size/alignment **differ** by platform. Each platform has its own expected values.

**Strategy:** parameterized by platform, with a per-platform expected-value table. The test asserts that for the given platform, the computed layout matches the expected entry.

**Required new tests:**

| Test | Field(s) | Expected per platform |
|---|---|---|
| `WithLong_TotalSize` | `long x;` | Linux: 8 · Win: 4 · x86_32: 4 |
| `WithUnsignedLong_TotalSize` | `unsigned long x;` | Linux: 8 · Win: 4 · x86_32: 4 |
| `WithLongDouble_TotalSize` | `long double x;` | Linux: 16 · Win: 8 · x86_32: 12 |
| `WithPointer_TotalSize` | `void* p;` | Linux: 8 · Win: 8 · x86_32: 4 |
| `WithSizeT_TotalSize` | `size_t s;` | Linux: 8 · Win: 8 · x86_32: 4 |
| `WithPtrDiffT_TotalSize` | `ptrdiff_t d;` | Linux: 8 · Win: 8 · x86_32: 4 |
| `MixedCharLong_TotalSize` | `char c; long l;` | Linux: 16 · Win: 8 · x86_32: 8 |
| `MixedCharLong_FieldOffsets` | `char c; long l;` | Linux: c@0, l@8 · Win: c@0, l@4 · x86_32: c@0, l@4 |
| `MixedPointerInt_TotalSize` | `int i; void* p;` | Linux: 16 · Win: 16 · x86_32: 8 |

### Category C — Optimizer divergence tests
Tests where the **optimal field order** differs by platform — same input fields, different `optimized_fields` and `bytes_saved` per platform.

**Strategy:** per-platform expected output. Confirms the optimizer correctly uses platform-specific alignment when sorting.

**Required new tests:**

| Test | Input fields | Expected per platform |
|---|---|---|
| `OptimizeDivergent_LongFirst` | `char c; long l; int i;` | Linux: original 24, optimized 16 (l, i, c) — saves 8 · Win/x86_32: original 12, optimized 12 (already aligned) — saves 0 |
| `OptimizeDivergent_PointerOrdering` | `char a; void* p; int b;` | x86_32: original 12, optimized 12 (p, b, a) — saves 0 (already optimal due to 4-byte ptr) · x64: original 24, optimized 16 — saves 8 |

## Implementation strategy (GoogleTest)

### Helper: parameterized fixture

```cpp
// In test/core/test_layout.cpp:

class LayoutByPlatform : public ::testing::TestWithParam<TargetPlatform> {
protected:
    TargetPlatform platform() const { return GetParam(); }
};

INSTANTIATE_TEST_SUITE_P(
    AllPlatforms,
    LayoutByPlatform,
    ::testing::Values(
        TargetPlatform::X86_64_LINUX,
        TargetPlatform::X86_64_WINDOWS,
        TargetPlatform::X86_32),
    [](const auto& info) {
        switch (info.param) {
            case TargetPlatform::X86_64_LINUX:   return "linux";
            case TargetPlatform::X86_64_WINDOWS: return "windows";
            case TargetPlatform::X86_32:         return "x86_32";
            default:                             return "unknown";
        }
    });
```

The label function gives readable test names: `LayoutByPlatform.BadOrder_TotalSize/linux`, `…/windows`, `…/x86_32`.

### Helper: field builder taking platform

```cpp
inline FieldInfo makeField(const char* name, PrimitiveType type,
                           TargetPlatform p, std::size_t idx) {
    return {name, type, getTypeInfo(type, p), idx};
}
```

Replaces the verbose three-line literal in current tests.

### Helper: per-platform expected-value table

For divergent tests:

```cpp
struct ExpectedLayout {
    std::size_t total_size;
    std::size_t total_alignment;
    std::size_t total_padding;
};

inline ExpectedLayout expectedFor(
    TargetPlatform p,
    const std::map<TargetPlatform, ExpectedLayout>& table) {
    auto it = table.find(p);
    if (it == table.end()) {
        ADD_FAILURE() << "No expected entry for platform " << toString(p);
        return {};
    }
    return it->second;
}
```

Used as:

```cpp
TEST_P(LayoutByPlatform, MixedCharLong_TotalSize) {
    std::vector<FieldInfo> fields = {
        makeField("c", PrimitiveType::CHAR, platform(), 0),
        makeField("l", PrimitiveType::LONG, platform(), 1),
    };
    auto layout = computeLayout("Mixed", fields);

    auto expected = expectedFor(platform(), {
        {TargetPlatform::X86_64_LINUX,   {16, 8, 7}},
        {TargetPlatform::X86_64_WINDOWS, { 8, 4, 3}},
        {TargetPlatform::X86_32,         { 8, 4, 3}},
    });
    EXPECT_EQ(layout.total_size,      expected.total_size);
    EXPECT_EQ(layout.total_alignment, expected.total_alignment);
    EXPECT_EQ(layout.total_padding,   expected.total_padding);
}
```

Self-documenting: anyone reading the test sees all three expected outcomes at a glance.

## Migration plan for the Developer

1. **Refactor existing tests** in [test/test_layout.cpp](../../test/test_layout.cpp) to `TEST_P(LayoutByPlatform, …)` form. Existing expected values stay (they're platform-invariant).
2. **Add the helpers** (`makeField`, `expectedFor`) in a new `test/core/test_helpers.hpp`.
3. **Add Category B tests** (9 tests in the table above).
4. **Add Category C tests** (2 tests in the table above).
5. **Re-run** under each native compiler in CI ([ADR-0011](0011-phase-0-setup.md)). All three platform parameter values produce green results in a single test binary on every host — no per-platform CI runner needed for these tests; they simulate platform behavior via `TargetPlatform` enum at the data level.
6. **Verify coverage uplift** with `gcov` / `llvm-cov` — the long / long double / pointer branches in `getTypeInfo` should now show ≥ 1 hit each.

## CI implications

Important: **no new CI jobs are needed**. The existing `native-linux` / `native-mac` / `native-windows` jobs ([ADR-0011](0011-phase-0-setup.md)) already run the test binary; parameterized tests run all three platform values inside a single binary on each host.

The only signal added is: if a tests fails on `…/linux` or `…/x86_32` parameter, we now catch it — previously the silent gap was the bug.

## Property-based tests (deferred)

A future ADR may add property-based tests asserting universal invariants:
- `total_size` is a multiple of `total_alignment`
- `total_size ≥ useful_data_size`
- `optimizeLayout(optimized).bytes_saved == 0` (idempotence)
- `optimized.total_size ≤ original.total_size`

These complement (don't replace) the explicit-value tests above. Defer until v1.x; the explicit table-driven approach is more readable and sufficient for v1.0.

## Consequences

- Layout engine and optimizer are exercised on all three production platforms in every test run.
- Test names are self-documenting (`/linux`, `/windows`, `/x86_32` suffixes).
- New platform-specific bugs are caught at the test stage, not in user reports.
- The expected-value tables in tests double as **documentation** for "what does this platform do?" — easier than reading `getTypeInfo` and tracing branches.
- No CI cost increase — same number of jobs, slightly more test cases per job.

## What this does NOT cover

- **Variant B** test coverage on the three platforms — handled separately via the CI matrix per [ADR-0004](0004-libclang-variant-b.md). libclang's own results are inherently platform-correct; what we test is our adapter's correctness, not the layout math (libclang owns that).
- **Stdlib heuristic table** divergence (libstdc++ vs libc++ vs MSVC STL per [ADR-0005](0005-custom-types-strategy.md)). These get their own tests when the parser ships in Phase 2.
- **Parser-spec fixtures.** This ADR uses inline `TEST_P` test cases. Parser-spec scenarios use file-based fixtures (`input.hpp` + `expected.json` pairs) per [ADR-0010 §"Test fixture format"](0010-parser-spec.md). Both styles coexist and serve different purposes; this ADR is for the layout/optimizer math, not for the parser's input → output contract.
- **WASM-specific behavior.** WASM builds run the same logical tests; no separate platform parameterization needed for the math (WASM target is x86_64-Linux ABI as far as `getTypeInfo` is concerned, since Emscripten emits LP64 conventions).

## References
- [src/core/types.hpp](../../src/core/types.hpp) — `getTypeInfo` platform branches
- [test/test_layout.cpp](../../test/test_layout.cpp) — current tests to refactor
- [ADR-0002](0002-file-structure.md) — test directory structure (`test/core/`)
- [ADR-0011](0011-phase-0-setup.md) — CI matrix

## Amendment (v1.2.0)

`x86_32` now follows the i386 System V ABI: `double`, `long long` and `(u)int64_t` are aligned to **4** inside structs, and `long double` is 12 bytes with alignment 4. The original text treated these types as platform-invariant, which no 32-bit Linux compiler does. The affected Category A tests carry a separate `x86_32` expectation.
