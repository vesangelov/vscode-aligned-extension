#include <gtest/gtest.h>
#include "layout_engine.hpp"
#include "optimizer.hpp"

// ─── helpers ──────────────────────────────────────────────────────────────────

static std::vector<FieldInfo> makeBadOrderFields()
{
    return {
        {"a", PrimitiveType::CHAR,   getTypeInfo(PrimitiveType::CHAR,   TargetPlatform::X86_64_WINDOWS), 0},
        {"b", PrimitiveType::DOUBLE, getTypeInfo(PrimitiveType::DOUBLE, TargetPlatform::X86_64_WINDOWS), 1},
        {"c", PrimitiveType::INT,    getTypeInfo(PrimitiveType::INT,    TargetPlatform::X86_64_WINDOWS), 2},
        {"d", PrimitiveType::CHAR,   getTypeInfo(PrimitiveType::CHAR,   TargetPlatform::X86_64_WINDOWS), 3},
    };
}

// struct BadOrder { char a; double b; int c; char d; }
// a@0(1), 7-byte pad, b@8(8), c@16(4), d@20(1), 3-byte trailing → size=24
static std::vector<FieldInfo> makeGoodOrderFields()
{
    return {
        {"b", PrimitiveType::DOUBLE, getTypeInfo(PrimitiveType::DOUBLE, TargetPlatform::X86_64_WINDOWS), 0},
        {"c", PrimitiveType::INT,    getTypeInfo(PrimitiveType::INT,    TargetPlatform::X86_64_WINDOWS), 1},
        {"a", PrimitiveType::CHAR,   getTypeInfo(PrimitiveType::CHAR,   TargetPlatform::X86_64_WINDOWS), 2},
        {"d", PrimitiveType::CHAR,   getTypeInfo(PrimitiveType::CHAR,   TargetPlatform::X86_64_WINDOWS), 3},
    };
}

// struct GoodOrder { double b; int c; char a; char d; }
// b@0(8), c@8(4), a@12(1), d@13(1), 2-byte trailing → size=16

// ─── computeLayout ────────────────────────────────────────────────────────────

TEST(ComputeLayout, BadOrder_TotalSize)
{
    auto layout = computeLayout("BadOrder", makeBadOrderFields());
    EXPECT_EQ(layout.total_size, 24u);
}

TEST(ComputeLayout, BadOrder_TotalAlignment)
{
    auto layout = computeLayout("BadOrder", makeBadOrderFields());
    EXPECT_EQ(layout.total_alignment, 8u);
}

TEST(ComputeLayout, BadOrder_UsefulDataSize)
{
    auto layout = computeLayout("BadOrder", makeBadOrderFields());
    EXPECT_EQ(layout.useful_data_size, 14u); // 1+8+4+1
}

TEST(ComputeLayout, BadOrder_TotalPadding)
{
    auto layout = computeLayout("BadOrder", makeBadOrderFields());
    EXPECT_EQ(layout.total_padding, 10u); // 7 internal + 3 trailing
}

TEST(ComputeLayout, BadOrder_TrailingPadding)
{
    auto layout = computeLayout("BadOrder", makeBadOrderFields());
    EXPECT_EQ(layout.trailing_padding, 3u);
}

TEST(ComputeLayout, BadOrder_FieldOffsets)
{
    auto layout = computeLayout("BadOrder", makeBadOrderFields());
    ASSERT_EQ(layout.fields.size(), 4u);
    EXPECT_EQ(layout.fields[0].offset, 0u);  // char a
    EXPECT_EQ(layout.fields[1].offset, 8u);  // double b
    EXPECT_EQ(layout.fields[2].offset, 16u); // int c
    EXPECT_EQ(layout.fields[3].offset, 20u); // char d
}

TEST(ComputeLayout, BadOrder_PaddingBefore)
{
    auto layout = computeLayout("BadOrder", makeBadOrderFields());
    ASSERT_EQ(layout.fields.size(), 4u);
    EXPECT_EQ(layout.fields[0].padding_before, 0u); // char a — no pad
    EXPECT_EQ(layout.fields[1].padding_before, 7u); // double b — 7-byte pad
    EXPECT_EQ(layout.fields[2].padding_before, 0u); // int c — already aligned
    EXPECT_EQ(layout.fields[3].padding_before, 0u); // char d — always aligned
}

TEST(ComputeLayout, GoodOrder_TotalSize)
{
    auto layout = computeLayout("GoodOrder", makeGoodOrderFields());
    EXPECT_EQ(layout.total_size, 16u);
}

TEST(ComputeLayout, GoodOrder_TotalPadding)
{
    auto layout = computeLayout("GoodOrder", makeGoodOrderFields());
    EXPECT_EQ(layout.total_padding, 2u); // only 2 trailing bytes
}

TEST(ComputeLayout, GoodOrder_TrailingPadding)
{
    auto layout = computeLayout("GoodOrder", makeGoodOrderFields());
    EXPECT_EQ(layout.trailing_padding, 2u);
}

TEST(ComputeLayout, GoodOrder_FieldOffsets)
{
    auto layout = computeLayout("GoodOrder", makeGoodOrderFields());
    ASSERT_EQ(layout.fields.size(), 4u);
    EXPECT_EQ(layout.fields[0].offset, 0u);  // double b
    EXPECT_EQ(layout.fields[1].offset, 8u);  // int c
    EXPECT_EQ(layout.fields[2].offset, 12u); // char a
    EXPECT_EQ(layout.fields[3].offset, 13u); // char d
}

TEST(ComputeLayout, GoodOrder_NoPaddingBefore)
{
    auto layout = computeLayout("GoodOrder", makeGoodOrderFields());
    for (const auto& f : layout.fields)
        EXPECT_EQ(f.padding_before, 0u) << "unexpected padding before field " << f.name;
}

TEST(ComputeLayout, SingleField_NoPadding)
{
    std::vector<FieldInfo> fields = {
        {"x", PrimitiveType::INT, getTypeInfo(PrimitiveType::INT, TargetPlatform::X86_64_WINDOWS), 0}
    };
    auto layout = computeLayout("Single", fields);
    EXPECT_EQ(layout.total_size, 4u);
    EXPECT_EQ(layout.total_alignment, 4u);
    EXPECT_EQ(layout.total_padding, 0u);
    EXPECT_EQ(layout.trailing_padding, 0u);
    EXPECT_EQ(layout.useful_data_size, 4u);
}

TEST(ComputeLayout, AllSameAlignment_NoPadding)
{
    std::vector<FieldInfo> fields = {
        {"a", PrimitiveType::INT, getTypeInfo(PrimitiveType::INT, TargetPlatform::X86_64_WINDOWS), 0},
        {"b", PrimitiveType::INT, getTypeInfo(PrimitiveType::INT, TargetPlatform::X86_64_WINDOWS), 1},
        {"c", PrimitiveType::INT, getTypeInfo(PrimitiveType::INT, TargetPlatform::X86_64_WINDOWS), 2},
    };
    auto layout = computeLayout("AllInt", fields);
    EXPECT_EQ(layout.total_size, 12u);
    EXPECT_EQ(layout.total_padding, 0u);
    EXPECT_EQ(layout.total_alignment, 4u);
}

TEST(ComputeLayout, FieldCount_MatchesInput)
{
    auto layout = computeLayout("BadOrder", makeBadOrderFields());
    EXPECT_EQ(layout.fields.size(), makeBadOrderFields().size());
}

// ─── optimizeLayout ───────────────────────────────────────────────────────────

TEST(OptimizeLayout, BadOrder_SavesBytes)
{
    auto result = optimizeLayout("BadOrder", makeBadOrderFields(), TargetPlatform::X86_64_WINDOWS);
    EXPECT_EQ(result.bytes_saved, 8u); // 24 → 16
}

TEST(OptimizeLayout, BadOrder_OptimizedSize)
{
    auto result = optimizeLayout("BadOrder", makeBadOrderFields(), TargetPlatform::X86_64_WINDOWS);
    EXPECT_EQ(result.optimized.total_size, 16u);
}

TEST(OptimizeLayout, BadOrder_OriginalSizePreserved)
{
    auto result = optimizeLayout("BadOrder", makeBadOrderFields(), TargetPlatform::X86_64_WINDOWS);
    EXPECT_EQ(result.original.total_size, 24u);
}

TEST(OptimizeLayout, BadOrder_NotAlreadyOptimal)
{
    auto result = optimizeLayout("BadOrder", makeBadOrderFields(), TargetPlatform::X86_64_WINDOWS);
    EXPECT_FALSE(result.is_already_optimal);
}

TEST(OptimizeLayout, GoodOrder_AlreadyOptimal)
{
    auto result = optimizeLayout("GoodOrder", makeGoodOrderFields(), TargetPlatform::X86_64_WINDOWS);
    EXPECT_TRUE(result.is_already_optimal);
    EXPECT_EQ(result.bytes_saved, 0u);
}

TEST(OptimizeLayout, GoodOrder_SizeUnchanged)
{
    auto result = optimizeLayout("GoodOrder", makeGoodOrderFields(), TargetPlatform::X86_64_WINDOWS);
    EXPECT_EQ(result.original.total_size, result.optimized.total_size);
}

TEST(OptimizeLayout, OptimizedFieldsSortedByAlignmentDesc)
{
    auto result = optimizeLayout("BadOrder", makeBadOrderFields(), TargetPlatform::X86_64_WINDOWS);
    const auto& f = result.optimized_fields;
    for (std::size_t i = 1; i < f.size(); ++i)
        EXPECT_GE(f[i - 1].type_info.alignment, f[i].type_info.alignment)
            << "fields not sorted at index " << i;
}

TEST(OptimizeLayout, OptimizedUsefulDataSizeUnchanged)
{
    auto result = optimizeLayout("BadOrder", makeBadOrderFields(), TargetPlatform::X86_64_WINDOWS);
    EXPECT_EQ(result.original.useful_data_size, result.optimized.useful_data_size);
}
