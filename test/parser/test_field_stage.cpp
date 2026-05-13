#include <gtest/gtest.h>

#include "parser/field_stage.hpp"
#include "parser/scope_stage.hpp"

namespace
{

using core::parser::classifyFields;
using core::parser::discoverScopes;
using core::parser::FieldsResult;
using core::parser::ScopeInfo;

// End-to-end harness: discover scopes (Stage 2) on `src`, then classify
// fields (Stage 3) of the first scope. Returns the FieldsResult plus the
// diagnostics from BOTH stages so tests can inspect them.
struct FieldCase
{
    std::string                 filename = "x.hpp";
    core::AnalysisResult        diags;
    core::parser::ScopeResult   scope_result;
    FieldsResult                fields;
    std::string                 src;

    void run(std::string s)
    {
        src = std::move(s);
        scope_result = discoverScopes(src, filename, diags);
        if (!scope_result.scopes.empty())
        {
            fields = classifyFields(src, scope_result.scopes.front(),
                                     filename, diags);
        }
    }
};

bool hasDiag(const std::vector<core::Diagnostic>& v, std::string_view code)
{
    for (const auto& d : v) if (d.code == code) return true;
    return false;
}

std::string joinBaseType(const std::vector<std::string>& toks)
{
    std::string s;
    for (std::size_t i = 0; i < toks.size(); ++i)
    {
        if (i > 0) s += ' ';
        s += toks[i];
    }
    return s;
}

} // namespace

// ─── Simple field declarations ───────────────────────────────────────────────

TEST(FieldStage, SinglePrimitiveField)
{
    FieldCase c;
    c.run("struct S { int x; };");
    ASSERT_EQ(c.fields.fields.size(), 1u);
    EXPECT_EQ(c.fields.fields[0].name, "x");
    EXPECT_EQ(joinBaseType(c.fields.fields[0].base_type_tokens), "int");
    EXPECT_FALSE(c.fields.fields[0].is_pointer);
    EXPECT_FALSE(c.fields.fields[0].is_reference);
}

TEST(FieldStage, MultipleFields_AllCaptured)
{
    FieldCase c;
    c.run("struct S { int a; double b; char c; };");
    ASSERT_EQ(c.fields.fields.size(), 3u);
    EXPECT_EQ(c.fields.fields[0].name, "a");
    EXPECT_EQ(c.fields.fields[1].name, "b");
    EXPECT_EQ(c.fields.fields[2].name, "c");
    EXPECT_EQ(joinBaseType(c.fields.fields[0].base_type_tokens), "int");
    EXPECT_EQ(joinBaseType(c.fields.fields[1].base_type_tokens), "double");
    EXPECT_EQ(joinBaseType(c.fields.fields[2].base_type_tokens), "char");
}

TEST(FieldStage, MultiTokenPrimitive)
{
    FieldCase c;
    c.run("struct S { unsigned long long x; };");
    ASSERT_EQ(c.fields.fields.size(), 1u);
    EXPECT_EQ(c.fields.fields[0].name, "x");
    EXPECT_EQ(joinBaseType(c.fields.fields[0].base_type_tokens), "unsigned long long");
}

TEST(FieldStage, QualifiedType)
{
    FieldCase c;
    c.run("struct S { std::uint64_t id; };");
    ASSERT_EQ(c.fields.fields.size(), 1u);
    EXPECT_EQ(c.fields.fields[0].name, "id");
    EXPECT_EQ(joinBaseType(c.fields.fields[0].base_type_tokens), "std :: uint64_t");
}

TEST(FieldStage, ConstQualifier_Stripped)
{
    FieldCase c;
    c.run("struct S { const int x; };");
    ASSERT_EQ(c.fields.fields.size(), 1u);
    EXPECT_EQ(c.fields.fields[0].name, "x");
    EXPECT_EQ(joinBaseType(c.fields.fields[0].base_type_tokens), "int");
}

// ─── Pointers and references ─────────────────────────────────────────────────

TEST(FieldStage, PointerField)
{
    FieldCase c;
    c.run("struct S { int* p; };");
    ASSERT_EQ(c.fields.fields.size(), 1u);
    EXPECT_EQ(c.fields.fields[0].name, "p");
    EXPECT_TRUE(c.fields.fields[0].is_pointer);
    EXPECT_EQ(joinBaseType(c.fields.fields[0].base_type_tokens), "int");
}

TEST(FieldStage, ReferenceField)
{
    FieldCase c;
    c.run("struct S { int& r; };");
    ASSERT_EQ(c.fields.fields.size(), 1u);
    EXPECT_TRUE(c.fields.fields[0].is_reference);
}

TEST(FieldStage, PointerBinding_FirstDeclaratorOnly)
{
    // C/C++ rule: `int* a, b;` → a is int*, b is int.
    FieldCase c;
    c.run("struct S { int* a, b, c; };");
    ASSERT_EQ(c.fields.fields.size(), 3u);
    EXPECT_EQ(c.fields.fields[0].name, "a");
    EXPECT_TRUE(c.fields.fields[0].is_pointer);
    EXPECT_EQ(c.fields.fields[1].name, "b");
    EXPECT_FALSE(c.fields.fields[1].is_pointer);
    EXPECT_EQ(c.fields.fields[2].name, "c");
    EXPECT_FALSE(c.fields.fields[2].is_pointer);
    EXPECT_TRUE(hasDiag(c.diags.warnings, "MULTIPLE_DECL_ON_LINE"));
}

TEST(FieldStage, PointerBinding_OnlyLaterDeclaratorIsPointer)
{
    FieldCase c;
    c.run("struct S { int a, *b; };");
    ASSERT_EQ(c.fields.fields.size(), 2u);
    EXPECT_EQ(c.fields.fields[0].name, "a");
    EXPECT_FALSE(c.fields.fields[0].is_pointer);
    EXPECT_EQ(c.fields.fields[1].name, "b");
    EXPECT_TRUE(c.fields.fields[1].is_pointer);
}

// ─── Arrays ──────────────────────────────────────────────────────────────────

TEST(FieldStage, ArrayField_SingleDim)
{
    FieldCase c;
    c.run("struct S { int a[10]; };");
    ASSERT_EQ(c.fields.fields.size(), 1u);
    EXPECT_EQ(c.fields.fields[0].name, "a");
    ASSERT_EQ(c.fields.fields[0].array_dims.size(), 1u);
    EXPECT_EQ(c.fields.fields[0].array_dims[0], 10u);
}

TEST(FieldStage, ArrayField_MultiDim)
{
    FieldCase c;
    c.run("struct S { int m[4][8]; };");
    ASSERT_EQ(c.fields.fields.size(), 1u);
    ASSERT_EQ(c.fields.fields[0].array_dims.size(), 2u);
    EXPECT_EQ(c.fields.fields[0].array_dims[0], 4u);
    EXPECT_EQ(c.fields.fields[0].array_dims[1], 8u);
}

TEST(FieldStage, ArrayField_PointerArray)
{
    FieldCase c;
    c.run("struct S { int* arr[5]; };");
    ASSERT_EQ(c.fields.fields.size(), 1u);
    EXPECT_TRUE(c.fields.fields[0].is_pointer);
    ASSERT_EQ(c.fields.fields[0].array_dims.size(), 1u);
    EXPECT_EQ(c.fields.fields[0].array_dims[0], 5u);
}

// ─── Initializers ────────────────────────────────────────────────────────────

TEST(FieldStage, FieldWithInitializer_Ignored)
{
    FieldCase c;
    c.run("struct S { int x = 42; };");
    ASSERT_EQ(c.fields.fields.size(), 1u);
    EXPECT_EQ(c.fields.fields[0].name, "x");
}

// ─── Bitfields ───────────────────────────────────────────────────────────────

TEST(FieldStage, Bitfield_MarksStruct)
{
    FieldCase c;
    c.run("struct S { unsigned int flags : 4; int payload; };");
    EXPECT_TRUE(c.fields.has_bitfield);
    EXPECT_TRUE(hasDiag(c.diags.warnings, "BITFIELD_DETECTED"));
    // The bitfield itself is not emitted; payload should be.
    ASSERT_EQ(c.fields.fields.size(), 1u);
    EXPECT_EQ(c.fields.fields[0].name, "payload");
}

// ─── Virtual methods ─────────────────────────────────────────────────────────

TEST(FieldStage, VirtualMethod_MarksPolymorphic)
{
    FieldCase c;
    c.run("struct S { int x; virtual void foo(); int y; };");
    EXPECT_TRUE(c.fields.is_polymorphic);
    EXPECT_TRUE(hasDiag(c.diags.warnings, "VIRTUAL_METHOD_DETECTED"));
}

TEST(FieldStage, OverrideKeyword_MarksPolymorphic)
{
    FieldCase c;
    c.run("struct S { void foo() override; };");
    EXPECT_TRUE(c.fields.is_polymorphic);
    EXPECT_TRUE(hasDiag(c.diags.warnings, "VIRTUAL_METHOD_DETECTED"));
}

TEST(FieldStage, FinalKeyword_MarksPolymorphic)
{
    FieldCase c;
    c.run("struct S { void foo() final; };");
    EXPECT_TRUE(c.fields.is_polymorphic);
}

// ─── Methods / ctors / dtors ─────────────────────────────────────────────────

TEST(FieldStage, Method_SkippedWithAggregateInfo)
{
    FieldCase c;
    c.run("struct S { int x; void foo(); void bar(int); };");
    EXPECT_EQ(c.fields.methods_skipped, 2u);
    EXPECT_TRUE(hasDiag(c.diags.warnings, "METHOD_SKIPPED"));
    ASSERT_EQ(c.fields.fields.size(), 1u);
    EXPECT_EQ(c.fields.fields[0].name, "x");
}

TEST(FieldStage, Destructor_Skipped)
{
    FieldCase c;
    c.run("struct S { int x; ~S(); };");
    EXPECT_EQ(c.fields.methods_skipped, 1u);
    ASSERT_EQ(c.fields.fields.size(), 1u);
}

TEST(FieldStage, Constructor_Skipped)
{
    FieldCase c;
    c.run("struct S { int x; S(); S(int v); };");
    EXPECT_EQ(c.fields.methods_skipped, 2u);
    ASSERT_EQ(c.fields.fields.size(), 1u);
}

TEST(FieldStage, InlineMethod_Skipped)
{
    FieldCase c;
    c.run("struct S { int x; int sum() { return x + x; } };");
    EXPECT_EQ(c.fields.methods_skipped, 1u);
    ASSERT_EQ(c.fields.fields.size(), 1u);
    EXPECT_EQ(c.fields.fields[0].name, "x");
}

// ─── Static fields ───────────────────────────────────────────────────────────

TEST(FieldStage, StaticField_SkippedWithAggregateInfo)
{
    FieldCase c;
    c.run("struct S { int x; static int count; static const char* name; };");
    EXPECT_EQ(c.fields.static_fields_skipped, 2u);
    EXPECT_TRUE(hasDiag(c.diags.warnings, "STATIC_FIELD_SKIPPED"));
    ASSERT_EQ(c.fields.fields.size(), 1u);
}

// ─── Access specifiers ───────────────────────────────────────────────────────

TEST(FieldStage, AccessSpecifiers_Skipped)
{
    FieldCase c;
    c.run("class C { public: int a; private: int b; protected: int c; };");
    ASSERT_EQ(c.fields.fields.size(), 3u);
    EXPECT_EQ(c.fields.fields[0].name, "a");
    EXPECT_EQ(c.fields.fields[1].name, "b");
    EXPECT_EQ(c.fields.fields[2].name, "c");
}

// ─── Friends, using, enum, template ──────────────────────────────────────────

TEST(FieldStage, Friend_Skipped)
{
    FieldCase c;
    c.run("struct S { int x; friend class F; friend void f(); };");
    ASSERT_EQ(c.fields.fields.size(), 1u);
    EXPECT_EQ(c.fields.fields[0].name, "x");
}

TEST(FieldStage, UsingInsideClass_Skipped)
{
    FieldCase c;
    c.run("struct S { int x; using Base::foo; };");
    ASSERT_EQ(c.fields.fields.size(), 1u);
}

TEST(FieldStage, TemplateMember_Unsupported)
{
    FieldCase c;
    c.run("struct S { int x; template<typename T> void foo(); };");
    EXPECT_TRUE(c.fields.has_unsupported_feature);
    EXPECT_TRUE(hasDiag(c.diags.warnings, "UNSUPPORTED_FEATURE"));
}

TEST(FieldStage, AutoField_Unsupported)
{
    FieldCase c;
    c.run("struct S { int x; auto y = 42; };");
    EXPECT_TRUE(c.fields.has_unsupported_feature);
}

// ─── Function pointer fields (Q1) ────────────────────────────────────────────

TEST(FieldStage, FunctionPointer_RecognizedAsPointer)
{
    FieldCase c;
    c.run("struct S { int x; void (*cb)(int); int y; };");
    ASSERT_EQ(c.fields.fields.size(), 3u);
    EXPECT_EQ(c.fields.fields[0].name, "x");
    EXPECT_EQ(c.fields.fields[1].name, "cb");
    EXPECT_TRUE(c.fields.fields[1].is_function_pointer);
    EXPECT_TRUE(c.fields.fields[1].is_pointer);
    EXPECT_EQ(c.fields.fields[2].name, "y");
}

// ─── Nested types with trailing fields (Q3) ──────────────────────────────────

TEST(FieldStage, NestedStructWithTrailingField)
{
    FieldCase c;
    c.run("struct Outer { struct Inner { int x; } inner; int y; };");
    ASSERT_EQ(c.scope_result.scopes.size(), 2u);
    EXPECT_EQ(c.scope_result.scopes[0].name, "Outer");
    EXPECT_EQ(c.scope_result.scopes[1].name, "Inner");
    // For Outer's body, fields should be `inner` (type Inner) and `y`.
    // The IN_FILE_CASCADE_USED info diagnostic is emitted by Stage 4 when
    // the cascade lookup actually fires (ADR-0003: at most once per struct);
    // Stage 3 alone does not emit it.
    ASSERT_EQ(c.fields.fields.size(), 2u);
    EXPECT_EQ(c.fields.fields[0].name, "inner");
    EXPECT_EQ(joinBaseType(c.fields.fields[0].base_type_tokens), "Inner");
    EXPECT_EQ(c.fields.fields[1].name, "y");
    EXPECT_FALSE(hasDiag(c.diags.warnings, "IN_FILE_CASCADE_USED"));
}

TEST(FieldStage, NestedStructWithoutTrailingField_NoExtraField)
{
    FieldCase c;
    c.run("struct Outer { struct Inner { int x; }; int y; };");
    ASSERT_EQ(c.fields.fields.size(), 1u);
    EXPECT_EQ(c.fields.fields[0].name, "y");
}

// ─── Multi-decl warning emitted once per line ────────────────────────────────

TEST(FieldStage, MultiDecl_WarningOncePerLine)
{
    FieldCase c;
    c.run("struct S { int a, b, c; double x, y; };");
    ASSERT_EQ(c.fields.fields.size(), 5u);
    // Two source lines with multi-decls (same line in this single-line source).
    std::size_t count = 0;
    for (const auto& d : c.diags.warnings)
        if (d.code == "MULTIPLE_DECL_ON_LINE") ++count;
    // Both multi-decls are on the same line → emitted once.
    EXPECT_EQ(count, 1u);
}

// ─── Source line tracking ────────────────────────────────────────────────────

TEST(FieldStage, SourceLine_Captured)
{
    FieldCase c;
    c.run(
        "struct S {\n"
        "    int a;\n"
        "    int b;\n"
        "    int c;\n"
        "};\n");
    ASSERT_EQ(c.fields.fields.size(), 3u);
    EXPECT_EQ(c.fields.fields[0].source_line, 2u);
    EXPECT_EQ(c.fields.fields[1].source_line, 3u);
    EXPECT_EQ(c.fields.fields[2].source_line, 4u);
}

// ─── Combined / regression ───────────────────────────────────────────────────

TEST(FieldStage, ComplexInput_AllArtefactsPresent)
{
    FieldCase c;
    c.run(
        "struct Order {\n"
        "public:\n"
        "    Order();\n"
        "    ~Order();\n"
        "    static int next_id;\n"
        "    int        id;\n"
        "    double     price;\n"
        "    uint64_t   timestamp;\n"
        "    char       symbol[8];\n"
        "    int        flags : 4;\n"
        "    void       process();\n"
        "};\n");
    EXPECT_TRUE(c.fields.has_bitfield);
    EXPECT_GE(c.fields.methods_skipped, 3u);
    EXPECT_GE(c.fields.static_fields_skipped, 1u);
    // Real fields: id, price, timestamp, symbol (bitfield `flags` excluded).
    ASSERT_EQ(c.fields.fields.size(), 4u);
    EXPECT_EQ(c.fields.fields[0].name, "id");
    EXPECT_EQ(c.fields.fields[1].name, "price");
    EXPECT_EQ(c.fields.fields[2].name, "timestamp");
    EXPECT_EQ(c.fields.fields[3].name, "symbol");
    ASSERT_EQ(c.fields.fields[3].array_dims.size(), 1u);
    EXPECT_EQ(c.fields.fields[3].array_dims[0], 8u);
}
