#include "core/layout_engine.hpp"
#include "core/optimizer.hpp"

#include <gtest/gtest.h>

#include "test_helpers.hpp"

// Platform-parameterized tests for the layout engine and optimizer (ADR-0013).
// Every test runs against all three TargetPlatform values; the suffix on the
// generated test name indicates which platform parameter is in play
// (e.g., LayoutByPlatform.BadOrder_TotalSize/linux).

// ─── helpers ──────────────────────────────────────────────────────────────────

// struct BadOrder { char a; double b; int c; char d; }
// 64-bit: a@0(1), 7-byte pad, b@8(8), c@16(4), d@20(1), 3-byte trailing → 24
// x86_32 aligns double to 4 inside structs (i386 System V ABI):
//         a@0(1), 3-byte pad, b@4(8), c@12(4), d@16(1), 3-byte trailing → 20
static std::vector<FieldInfo> makeBadOrderFields(TargetPlatform p)
{
    return {
        makeField("a", PrimitiveType::CHAR, p, 0),
        makeField("b", PrimitiveType::DOUBLE, p, 1),
        makeField("c", PrimitiveType::INT, p, 2),
        makeField("d", PrimitiveType::CHAR, p, 3),
    };
}

// struct GoodOrder { double b; int c; char a; char d; }
// All three platforms:
//   b@0(8), c@8(4), a@12(1), d@13(1), 2-byte trailing → size = 16
static std::vector<FieldInfo> makeGoodOrderFields(TargetPlatform p)
{
    return {
        makeField("b", PrimitiveType::DOUBLE, p, 0),
        makeField("c", PrimitiveType::INT, p, 1),
        makeField("a", PrimitiveType::CHAR, p, 2),
        makeField("d", PrimitiveType::CHAR, p, 3),
    };
}

// ─── parameterized fixture ────────────────────────────────────────────────────

class LayoutByPlatform : public ::testing::TestWithParam<TargetPlatform>
{
protected:
    TargetPlatform platform() const
    {
        return GetParam();
    }
};

INSTANTIATE_TEST_SUITE_P(AllPlatforms,
                         LayoutByPlatform,
                         ::testing::Values(TargetPlatform::X86_64_LINUX,
                                           TargetPlatform::X86_64_WINDOWS,
                                           TargetPlatform::X86_32),
                         [](const auto& info) -> std::string
                         {
                             switch (info.param)
                             {
                             case TargetPlatform::X86_64_LINUX:
                                 return "linux";
                             case TargetPlatform::X86_64_WINDOWS:
                                 return "windows";
                             case TargetPlatform::X86_32:
                                 return "x86_32";
                             }
                             return "unknown";
                         });

// ─── Category A — platform-invariant (computeLayout) ──────────────────────────

TEST_P(LayoutByPlatform, BadOrder_TotalSize)
{
    auto layout = computeLayout("BadOrder", makeBadOrderFields(platform()));
    EXPECT_EQ(layout.total_size, platform() == TargetPlatform::X86_32 ? 20u : 24u);
}

TEST_P(LayoutByPlatform, BadOrder_TotalAlignment)
{
    auto layout = computeLayout("BadOrder", makeBadOrderFields(platform()));
    EXPECT_EQ(layout.total_alignment, platform() == TargetPlatform::X86_32 ? 4u : 8u);
}

TEST_P(LayoutByPlatform, BadOrder_UsefulDataSize)
{
    auto layout = computeLayout("BadOrder", makeBadOrderFields(platform()));
    EXPECT_EQ(layout.useful_data_size, 14u); // 1+8+4+1
}

TEST_P(LayoutByPlatform, BadOrder_TotalPadding)
{
    auto layout = computeLayout("BadOrder", makeBadOrderFields(platform()));
    EXPECT_EQ(layout.total_padding,
              platform() == TargetPlatform::X86_32 ? 6u : 10u); // 3/7 internal + 3 trailing
}

TEST_P(LayoutByPlatform, BadOrder_TrailingPadding)
{
    auto layout = computeLayout("BadOrder", makeBadOrderFields(platform()));
    EXPECT_EQ(layout.trailing_padding, 3u);
}

TEST_P(LayoutByPlatform, BadOrder_FieldOffsets)
{
    auto layout = computeLayout("BadOrder", makeBadOrderFields(platform()));
    ASSERT_EQ(layout.fields.size(), 4u);
    EXPECT_EQ(layout.fields[0].offset, 0u); // char a
    const std::size_t b = platform() == TargetPlatform::X86_32 ? 4u : 8u;
    EXPECT_EQ(layout.fields[1].offset, b);      // double b
    EXPECT_EQ(layout.fields[2].offset, b + 8);  // int c
    EXPECT_EQ(layout.fields[3].offset, b + 12); // char d
}

TEST_P(LayoutByPlatform, BadOrder_PaddingBefore)
{
    auto layout = computeLayout("BadOrder", makeBadOrderFields(platform()));
    ASSERT_EQ(layout.fields.size(), 4u);
    EXPECT_EQ(layout.fields[0].padding_before, 0u);
    EXPECT_EQ(layout.fields[1].padding_before, platform() == TargetPlatform::X86_32 ? 3u : 7u);
    EXPECT_EQ(layout.fields[2].padding_before, 0u);
    EXPECT_EQ(layout.fields[3].padding_before, 0u);
}

TEST_P(LayoutByPlatform, GoodOrder_TotalSize)
{
    auto layout = computeLayout("GoodOrder", makeGoodOrderFields(platform()));
    EXPECT_EQ(layout.total_size, 16u);
}

TEST_P(LayoutByPlatform, GoodOrder_TotalPadding)
{
    auto layout = computeLayout("GoodOrder", makeGoodOrderFields(platform()));
    EXPECT_EQ(layout.total_padding, 2u);
}

TEST_P(LayoutByPlatform, GoodOrder_TrailingPadding)
{
    auto layout = computeLayout("GoodOrder", makeGoodOrderFields(platform()));
    EXPECT_EQ(layout.trailing_padding, 2u);
}

TEST_P(LayoutByPlatform, GoodOrder_FieldOffsets)
{
    auto layout = computeLayout("GoodOrder", makeGoodOrderFields(platform()));
    ASSERT_EQ(layout.fields.size(), 4u);
    EXPECT_EQ(layout.fields[0].offset, 0u);
    EXPECT_EQ(layout.fields[1].offset, 8u);
    EXPECT_EQ(layout.fields[2].offset, 12u);
    EXPECT_EQ(layout.fields[3].offset, 13u);
}

TEST_P(LayoutByPlatform, GoodOrder_NoPaddingBefore)
{
    auto layout = computeLayout("GoodOrder", makeGoodOrderFields(platform()));
    for (const auto& f : layout.fields)
        EXPECT_EQ(f.padding_before, 0u) << "unexpected padding before field " << f.name;
}

TEST_P(LayoutByPlatform, SingleField_NoPadding)
{
    std::vector<FieldInfo> fields = { makeField("x", PrimitiveType::INT, platform(), 0) };
    auto layout = computeLayout("Single", fields);
    EXPECT_EQ(layout.total_size, 4u);
    EXPECT_EQ(layout.total_alignment, 4u);
    EXPECT_EQ(layout.total_padding, 0u);
    EXPECT_EQ(layout.trailing_padding, 0u);
    EXPECT_EQ(layout.useful_data_size, 4u);
}

TEST_P(LayoutByPlatform, AllSameAlignment_NoPadding)
{
    std::vector<FieldInfo> fields = {
        makeField("a", PrimitiveType::INT, platform(), 0),
        makeField("b", PrimitiveType::INT, platform(), 1),
        makeField("c", PrimitiveType::INT, platform(), 2),
    };
    auto layout = computeLayout("AllInt", fields);
    EXPECT_EQ(layout.total_size, 12u);
    EXPECT_EQ(layout.total_padding, 0u);
    EXPECT_EQ(layout.total_alignment, 4u);
}

TEST_P(LayoutByPlatform, FieldCount_MatchesInput)
{
    auto layout = computeLayout("BadOrder", makeBadOrderFields(platform()));
    EXPECT_EQ(layout.fields.size(), makeBadOrderFields(platform()).size());
}

// ─── Category A — platform-invariant (optimizeLayout) ─────────────────────────

TEST_P(LayoutByPlatform, OptimizeBadOrder_SavesBytes)
{
    auto result = optimizeLayout("BadOrder", makeBadOrderFields(platform()), platform());
    EXPECT_EQ(result.bytes_saved, platform() == TargetPlatform::X86_32 ? 4u : 8u); // 20/24 → 16
}

TEST_P(LayoutByPlatform, OptimizeBadOrder_OptimizedSize)
{
    auto result = optimizeLayout("BadOrder", makeBadOrderFields(platform()), platform());
    EXPECT_EQ(result.optimized.total_size, 16u);
}

TEST_P(LayoutByPlatform, OptimizeBadOrder_OriginalSizePreserved)
{
    auto result = optimizeLayout("BadOrder", makeBadOrderFields(platform()), platform());
    EXPECT_EQ(result.original.total_size, platform() == TargetPlatform::X86_32 ? 20u : 24u);
}

TEST_P(LayoutByPlatform, OptimizeBadOrder_NotAlreadyOptimal)
{
    auto result = optimizeLayout("BadOrder", makeBadOrderFields(platform()), platform());
    EXPECT_FALSE(result.is_already_optimal);
}

TEST_P(LayoutByPlatform, OptimizeGoodOrder_AlreadyOptimal)
{
    auto result = optimizeLayout("GoodOrder", makeGoodOrderFields(platform()), platform());
    EXPECT_TRUE(result.is_already_optimal);
    EXPECT_EQ(result.bytes_saved, 0u);
}

TEST_P(LayoutByPlatform, OptimizeGoodOrder_SizeUnchanged)
{
    auto result = optimizeLayout("GoodOrder", makeGoodOrderFields(platform()), platform());
    EXPECT_EQ(result.original.total_size, result.optimized.total_size);
}

TEST_P(LayoutByPlatform, OptimizeBadOrder_FieldsSortedByAlignmentDesc)
{
    auto result = optimizeLayout("BadOrder", makeBadOrderFields(platform()), platform());
    const auto& f = result.optimized_fields;
    for (std::size_t i = 1; i < f.size(); ++i)
        EXPECT_GE(f[i - 1].type_info.alignment, f[i].type_info.alignment)
            << "fields not sorted at index " << i;
}

TEST_P(LayoutByPlatform, OptimizeBadOrder_UsefulDataSizeUnchanged)
{
    auto result = optimizeLayout("BadOrder", makeBadOrderFields(platform()), platform());
    EXPECT_EQ(result.original.useful_data_size, result.optimized.useful_data_size);
}

TEST_P(LayoutByPlatform, OptimizeResult_DiagnosticsDefaultEmpty)
{
    // Phase 1: OptimizationResult gained warnings[]/errors[] (ADR-0007). Pure
    // layout math emits neither.
    auto result = optimizeLayout("BadOrder", makeBadOrderFields(platform()), platform());
    EXPECT_TRUE(result.warnings.empty());
    EXPECT_TRUE(result.errors.empty());
}

// ─── Category B — platform-divergent (single-field divergence) ────────────────

TEST_P(LayoutByPlatform, WithLong_TotalSize)
{
    std::vector<FieldInfo> fields = { makeField("x", PrimitiveType::LONG, platform(), 0) };
    auto layout = computeLayout("WithLong", fields);
    auto expected = expectedFor(platform(),
                                /* linux   */ { 8, 8, 0 },
                                /* windows */ { 4, 4, 0 },
                                /* x86_32  */ { 4, 4, 0 });
    EXPECT_EQ(layout.total_size, expected.total_size);
    EXPECT_EQ(layout.total_alignment, expected.total_alignment);
}

TEST_P(LayoutByPlatform, WithUnsignedLong_TotalSize)
{
    std::vector<FieldInfo> fields = { makeField("x", PrimitiveType::ULONG, platform(), 0) };
    auto layout = computeLayout("WithULong", fields);
    auto expected = expectedFor(platform(),
                                /* linux   */ { 8, 8, 0 },
                                /* windows */ { 4, 4, 0 },
                                /* x86_32  */ { 4, 4, 0 });
    EXPECT_EQ(layout.total_size, expected.total_size);
    EXPECT_EQ(layout.total_alignment, expected.total_alignment);
}

TEST_P(LayoutByPlatform, WithLongDouble_TotalSize)
{
    std::vector<FieldInfo> fields = { makeField("x", PrimitiveType::LONG_DOUBLE, platform(), 0) };
    auto layout = computeLayout("WithLongDouble", fields);
    auto expected = expectedFor(platform(),
                                /* linux   */ { 16, 16, 0 },
                                /* windows */ { 8, 8, 0 },
                                /* x86_32  */ { 12, 4, 0 });
    EXPECT_EQ(layout.total_size, expected.total_size);
    EXPECT_EQ(layout.total_alignment, expected.total_alignment);
}

TEST_P(LayoutByPlatform, WithPointer_TotalSize)
{
    std::vector<FieldInfo> fields = { makeField("p", PrimitiveType::POINTER, platform(), 0) };
    auto layout = computeLayout("WithPointer", fields);
    auto expected = expectedFor(platform(),
                                /* linux   */ { 8, 8, 0 },
                                /* windows */ { 8, 8, 0 },
                                /* x86_32  */ { 4, 4, 0 });
    EXPECT_EQ(layout.total_size, expected.total_size);
    EXPECT_EQ(layout.total_alignment, expected.total_alignment);
}

TEST_P(LayoutByPlatform, WithSizeT_TotalSize)
{
    std::vector<FieldInfo> fields = { makeField("s", PrimitiveType::SIZE_T, platform(), 0) };
    auto layout = computeLayout("WithSizeT", fields);
    auto expected = expectedFor(platform(),
                                /* linux   */ { 8, 8, 0 },
                                /* windows */ { 8, 8, 0 },
                                /* x86_32  */ { 4, 4, 0 });
    EXPECT_EQ(layout.total_size, expected.total_size);
}

TEST_P(LayoutByPlatform, WithPtrDiffT_TotalSize)
{
    std::vector<FieldInfo> fields = { makeField("d", PrimitiveType::PTRDIFF_T, platform(), 0) };
    auto layout = computeLayout("WithPtrDiffT", fields);
    auto expected = expectedFor(platform(),
                                /* linux   */ { 8, 8, 0 },
                                /* windows */ { 8, 8, 0 },
                                /* x86_32  */ { 4, 4, 0 });
    EXPECT_EQ(layout.total_size, expected.total_size);
}

TEST_P(LayoutByPlatform, MixedCharLong_TotalSize)
{
    std::vector<FieldInfo> fields = {
        makeField("c", PrimitiveType::CHAR, platform(), 0),
        makeField("l", PrimitiveType::LONG, platform(), 1),
    };
    auto layout = computeLayout("Mixed", fields);
    auto expected = expectedFor(platform(),
                                /* linux   */ { 16, 8, 7 },
                                /* windows */ { 8, 4, 3 },
                                /* x86_32  */ { 8, 4, 3 });
    EXPECT_EQ(layout.total_size, expected.total_size);
    EXPECT_EQ(layout.total_alignment, expected.total_alignment);
    EXPECT_EQ(layout.total_padding, expected.total_padding);
}

TEST_P(LayoutByPlatform, MixedCharLong_FieldOffsets)
{
    std::vector<FieldInfo> fields = {
        makeField("c", PrimitiveType::CHAR, platform(), 0),
        makeField("l", PrimitiveType::LONG, platform(), 1),
    };
    auto layout = computeLayout("Mixed", fields);
    ASSERT_EQ(layout.fields.size(), 2u);
    EXPECT_EQ(layout.fields[0].offset, 0u);
    if (platform() == TargetPlatform::X86_64_LINUX)
        EXPECT_EQ(layout.fields[1].offset, 8u);
    else
        EXPECT_EQ(layout.fields[1].offset, 4u);
}

TEST_P(LayoutByPlatform, MixedPointerInt_TotalSize)
{
    std::vector<FieldInfo> fields = {
        makeField("i", PrimitiveType::INT, platform(), 0),
        makeField("p", PrimitiveType::POINTER, platform(), 1),
    };
    auto layout = computeLayout("MixedPI", fields);
    auto expected = expectedFor(platform(),
                                /* linux   */ { 16, 8, 4 },
                                /* windows */ { 16, 8, 4 },
                                /* x86_32  */ { 8, 4, 0 });
    EXPECT_EQ(layout.total_size, expected.total_size);
}

// ─── Category C — optimizer divergence ────────────────────────────────────────

TEST_P(LayoutByPlatform, OptimizeDivergent_LongFirst)
{
    std::vector<FieldInfo> fields = {
        makeField("c", PrimitiveType::CHAR, platform(), 0),
        makeField("l", PrimitiveType::LONG, platform(), 1),
        makeField("i", PrimitiveType::INT, platform(), 2),
    };
    auto result = optimizeLayout("Divergent", fields, platform());

    if (platform() == TargetPlatform::X86_64_LINUX)
    {
        // long is 8B; original c@0,7pad,l@8,i@16,4pad → 24B
        // optimized: l@0,i@8,c@12,3pad → 16B (saved 8)
        EXPECT_EQ(result.original.total_size, 24u);
        EXPECT_EQ(result.optimized.total_size, 16u);
        EXPECT_EQ(result.bytes_saved, 8u);
    }
    else
    {
        // long is 4B; original c@0,3pad,l@4,i@8 → 12B (already aligned)
        // stable_sort by (align desc, size desc) yields l, i, c → 12B
        EXPECT_EQ(result.original.total_size, 12u);
        EXPECT_EQ(result.optimized.total_size, 12u);
        EXPECT_EQ(result.bytes_saved, 0u);
    }
}

TEST_P(LayoutByPlatform, OptimizeDivergent_PointerOrdering)
{
    std::vector<FieldInfo> fields = {
        makeField("a", PrimitiveType::CHAR, platform(), 0),
        makeField("p", PrimitiveType::POINTER, platform(), 1),
        makeField("b", PrimitiveType::INT, platform(), 2),
    };
    auto result = optimizeLayout("PtrOrder", fields, platform());

    if (platform() == TargetPlatform::X86_32)
    {
        // 4-byte pointer; original a@0,3pad,p@4,b@8 → 12B; already optimal
        EXPECT_EQ(result.original.total_size, 12u);
        EXPECT_EQ(result.optimized.total_size, 12u);
        EXPECT_EQ(result.bytes_saved, 0u);
    }
    else
    {
        // 8-byte pointer; original a@0,7pad,p@8,b@16,4pad → 24B
        // optimized p@0,b@8,a@12,3pad → 16B (saved 8)
        EXPECT_EQ(result.original.total_size, 24u);
        EXPECT_EQ(result.optimized.total_size, 16u);
        EXPECT_EQ(result.bytes_saved, 8u);
    }
}

// Pinned-field contract (ADR-0012): fields marked is_pinned MUST keep their
// original-order position at the front of the optimized layout. Models the
// synthetic vtable pointer of polymorphic structs.
TEST_P(LayoutByPlatform, Optimize_PinnedFieldStaysFirst)
{
    FieldInfo vptr = makeField("__vtable_ptr", PrimitiveType::POINTER, platform(), 0);
    vptr.is_pinned = true;
    std::vector<FieldInfo> fields = {
        vptr,
        makeField("flag", PrimitiveType::CHAR, platform(), 1),
        makeField("ts", PrimitiveType::DOUBLE, platform(), 2),
        makeField("cnt", PrimitiveType::INT, platform(), 3),
    };
    auto result = optimizeLayout("Renderer", fields, platform());

    ASSERT_FALSE(result.optimized_fields.empty());
    // The vtable pointer must be first regardless of alignment ordering on
    // the rest of the fields.
    EXPECT_EQ(result.optimized_fields.front().name, "__vtable_ptr");

    // Of the remaining fields, double > int > char by alignment, so the
    // post-vptr order on 64-bit is ts, cnt, flag.
    if (platform() != TargetPlatform::X86_32)
    {
        ASSERT_EQ(result.optimized_fields.size(), 4u);
        EXPECT_EQ(result.optimized_fields[1].name, "ts");
        EXPECT_EQ(result.optimized_fields[2].name, "cnt");
        EXPECT_EQ(result.optimized_fields[3].name, "flag");
    }
}

// Multiple pinned fields keep their *relative original order* — needed for
// the future inheritance feature (base-class subobject layout).
TEST_P(LayoutByPlatform, Optimize_MultiplePinnedKeepRelativeOrder)
{
    FieldInfo base = makeField("__base", PrimitiveType::POINTER, platform(), 0);
    base.is_pinned = true;
    FieldInfo vptr = makeField("__vtable_ptr", PrimitiveType::POINTER, platform(), 1);
    vptr.is_pinned = true;
    std::vector<FieldInfo> fields = {
        base,
        vptr,
        makeField("flag", PrimitiveType::CHAR, platform(), 2),
        makeField("ts", PrimitiveType::DOUBLE, platform(), 3),
    };
    auto result = optimizeLayout("Derived", fields, platform());

    ASSERT_GE(result.optimized_fields.size(), 2u);
    EXPECT_EQ(result.optimized_fields[0].name, "__base");
    EXPECT_EQ(result.optimized_fields[1].name, "__vtable_ptr");
}

// ─── Optimizer edge cases ─────────────────────────────────────────────────────

static FieldInfo rawField(const char* name, std::size_t size, std::size_t align, std::size_t index)
{
    return { name, PrimitiveType::CUSTOM_TYPE, { size, align }, index };
}

// A pinned 4-byte base followed by int, double is already optimal at 16 bytes;
// sorting by alignment alone gives base, double, int = 24 and used to make
// bytes_saved underflow.
TEST(Optimizer, PinnedBase_NeverSuggestsLargerLayout)
{
    std::vector<FieldInfo> fields = { rawField("__base", 4, 4, 0),
                                      rawField("i", 4, 4, 1),
                                      rawField("d", 8, 8, 2) };
    fields[0].is_pinned = true;
    const auto r = optimizeLayout("Derived", fields, TargetPlatform::X86_64_LINUX);
    EXPECT_EQ(r.original.total_size, 16u);
    EXPECT_EQ(r.optimized.total_size, 16u);
    EXPECT_EQ(r.bytes_saved, 0u);
    EXPECT_TRUE(r.is_already_optimal);
}

TEST(Optimizer, PinnedBase_GapIsFilled)
{
    std::vector<FieldInfo> fields = { rawField("__base", 4, 4, 0),
                                      rawField("d", 8, 8, 1),
                                      rawField("i", 4, 4, 2) };
    fields[0].is_pinned = true;
    const auto r = optimizeLayout("Derived", fields, TargetPlatform::X86_64_LINUX);
    EXPECT_EQ(r.original.total_size, 24u);
    EXPECT_EQ(r.optimized.total_size, 16u);
    EXPECT_EQ(r.optimized_fields[1].name, "i");
}

TEST(Optimizer, FlexibleArray_StaysLast)
{
    std::vector<FieldInfo> fields = { rawField("a", 1, 1, 0),
                                      rawField("d", 8, 8, 1),
                                      rawField("n", 4, 4, 2),
                                      rawField("data", 0, 8, 3) };
    fields[3].is_pinned_last = true;
    const auto r = optimizeLayout("Msg", fields, TargetPlatform::X86_64_LINUX);
    EXPECT_EQ(r.optimized.total_size, 16u);
    EXPECT_EQ(r.optimized_fields.back().name, "data");
}
