#include "parser/scope_stage.hpp"

#include <gtest/gtest.h>

namespace
{

using core::parser::discoverScopes;
using core::parser::ScopeInfo;
using core::parser::ScopeResult;

struct ScopeCase
{
    std::string filename = "x.hpp";
    core::AnalysisResult diags;
    ScopeResult result;

    void run(std::string_view src)
    {
        result = discoverScopes(src, filename, diags);
    }
};

bool hasDiagWithCode(const std::vector<core::Diagnostic>& v, std::string_view code)
{
    for (const auto& d : v)
        if (d.code == code)
            return true;
    return false;
}

} // namespace

// ─── Empty / trivial input ───────────────────────────────────────────────────

TEST(ScopeStage, EmptyInput_NoScopes)
{
    ScopeCase c;
    c.run("");
    EXPECT_TRUE(c.result.scopes.empty());
    EXPECT_TRUE(c.diags.errors.empty());
    EXPECT_TRUE(c.diags.warnings.empty());
}

TEST(ScopeStage, OnlyWhitespace_NoScopes)
{
    ScopeCase c;
    c.run("   \n\n\t  \n");
    EXPECT_TRUE(c.result.scopes.empty());
}

// ─── Single struct / class / union ───────────────────────────────────────────

TEST(ScopeStage, SingleStruct_Discovered)
{
    ScopeCase c;
    c.run("struct Foo { int x; };");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_EQ(c.result.scopes[0].name, "Foo");
    EXPECT_EQ(c.result.scopes[0].qualified_name, "Foo");
    EXPECT_EQ(c.result.scopes[0].kind, ScopeInfo::Kind::Struct);
    EXPECT_FALSE(c.result.scopes[0].is_anonymous);
    EXPECT_FALSE(c.result.scopes[0].has_inheritance);
    EXPECT_EQ(c.result.scopes[0].source_line, 1u);
    EXPECT_EQ(c.result.scopes[0].parent_index, -1);
}

TEST(ScopeStage, ClassKeyword_Recognized)
{
    ScopeCase c;
    c.run("class C { int x; };");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_EQ(c.result.scopes[0].kind, ScopeInfo::Kind::Class);
    EXPECT_EQ(c.result.scopes[0].name, "C");
}

TEST(ScopeStage, BodyRange_PointsAtBraces)
{
    ScopeCase c;
    c.run("struct S { int x; };");
    //    0         11         20
    //    s         {          }
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_EQ(c.result.scopes[0].body_start, 9u); // position of {
    EXPECT_EQ(c.result.scopes[0].body_end, 18u);  // position of }
}

// ─── Forward declarations ────────────────────────────────────────────────────

TEST(ScopeStage, ForwardDecl_Skipped)
{
    ScopeCase c;
    c.run("struct Foo;");
    EXPECT_TRUE(c.result.scopes.empty());
    EXPECT_TRUE(c.diags.warnings.empty());
}

TEST(ScopeStage, ForwardDecl_FollowedByDefinition_OnlyDefinitionEmitted)
{
    ScopeCase c;
    c.run("struct Foo;\n"
          "struct Foo { int x; };\n");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_EQ(c.result.scopes[0].name, "Foo");
    EXPECT_EQ(c.result.scopes[0].source_line, 2u);
}

// ─── Multiple top-level structs ──────────────────────────────────────────────

TEST(ScopeStage, MultipleStructs_AllDiscoveredInOrder)
{
    ScopeCase c;
    c.run("struct A {};\n"
          "struct B {};\n"
          "struct C {};\n");
    ASSERT_EQ(c.result.scopes.size(), 3u);
    EXPECT_EQ(c.result.scopes[0].name, "A");
    EXPECT_EQ(c.result.scopes[1].name, "B");
    EXPECT_EQ(c.result.scopes[2].name, "C");
}

// ─── Namespaces ──────────────────────────────────────────────────────────────

TEST(ScopeStage, Namespace_QualifiesName)
{
    ScopeCase c;
    c.run("namespace ns { struct Foo {}; }");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_EQ(c.result.scopes[0].name, "Foo");
    EXPECT_EQ(c.result.scopes[0].qualified_name, "ns::Foo");
}

TEST(ScopeStage, NestedNamespaces_Joined)
{
    ScopeCase c;
    c.run("namespace a { namespace b { struct Foo {}; } }");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_EQ(c.result.scopes[0].qualified_name, "a::b::Foo");
}

TEST(ScopeStage, AnonymousNamespace_NoNamespacePrefix)
{
    ScopeCase c;
    c.run("namespace { struct Foo {}; }");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_EQ(c.result.scopes[0].qualified_name, "Foo");
}

TEST(ScopeStage, NestedNamespaceCxx17_Joined)
{
    ScopeCase c;
    c.run("namespace a::b { struct Foo {}; }");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_EQ(c.result.scopes[0].qualified_name, "a::b::Foo");
}

// ─── Nested types ────────────────────────────────────────────────────────────

TEST(ScopeStage, NestedStruct_BothEmitted_QualifiedName)
{
    ScopeCase c;
    c.run("struct Outer { struct Inner { int x; } inner; };");
    ASSERT_EQ(c.result.scopes.size(), 2u);
    EXPECT_EQ(c.result.scopes[0].name, "Outer");
    EXPECT_EQ(c.result.scopes[0].qualified_name, "Outer");
    EXPECT_EQ(c.result.scopes[1].name, "Inner");
    EXPECT_EQ(c.result.scopes[1].qualified_name, "Outer::Inner");
    EXPECT_EQ(c.result.scopes[1].parent_index, 0);
}

TEST(ScopeStage, NestedStruct_InsideNamespace_FullyQualified)
{
    ScopeCase c;
    c.run("namespace ns { struct Outer { struct Inner {}; }; }");
    ASSERT_EQ(c.result.scopes.size(), 2u);
    EXPECT_EQ(c.result.scopes[0].qualified_name, "ns::Outer");
    EXPECT_EQ(c.result.scopes[1].qualified_name, "ns::Outer::Inner");
}

// ─── Anonymous structs / unions ──────────────────────────────────────────────

TEST(ScopeStage, AnonymousStruct_WarnsAndSkips)
{
    ScopeCase c;
    c.run("struct { int x; };");
    EXPECT_TRUE(c.result.scopes.empty());
    EXPECT_TRUE(hasDiagWithCode(c.diags.warnings, "ANONYMOUS_STRUCT"));
}

TEST(ScopeStage, AnonymousUnion_WarnsAndSkips)
{
    ScopeCase c;
    c.run("union { int i; float f; };");
    EXPECT_TRUE(c.result.scopes.empty());
    EXPECT_TRUE(hasDiagWithCode(c.diags.warnings, "ANONYMOUS_STRUCT"));
}

// v1.x: named unions are now modeled (not skipped). scope_stage emits a
// ScopeInfo with Kind::Union; the pipeline computes union layout.
TEST(ScopeStage, NamedUnion_EmitsScope)
{
    ScopeCase c;
    c.run("union U { int i; float f; };");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_EQ(c.result.scopes[0].name, "U");
    EXPECT_EQ(c.result.scopes[0].kind, ScopeInfo::Kind::Union);
    EXPECT_FALSE(hasDiagWithCode(c.diags.warnings, "UNSUPPORTED_FEATURE"));
}

// ─── Inheritance ─────────────────────────────────────────────────────────────

// v1.x: scope_stage now captures base specifiers into ScopeInfo::bases
// instead of warning. The pipeline owns the modeled-vs-unsupported decision
// and emits the user-facing INHERITANCE_* diagnostics.
TEST(ScopeStage, Inheritance_PopulatesBases)
{
    ScopeCase c;
    c.run("struct Base {}; struct Derived : public Base { int y; };");
    ASSERT_EQ(c.result.scopes.size(), 2u);
    EXPECT_EQ(c.result.scopes[0].name, "Base");
    EXPECT_EQ(c.result.scopes[1].name, "Derived");
    EXPECT_TRUE(c.result.scopes[1].has_inheritance);
    EXPECT_FALSE(c.result.scopes[0].has_inheritance);
    ASSERT_EQ(c.result.scopes[1].bases.size(), 1u);
    EXPECT_EQ(c.result.scopes[1].bases[0].name, "Base");
    EXPECT_FALSE(c.result.scopes[1].bases[0].is_virtual);
}

TEST(ScopeStage, MultipleBases_AllCaptured)
{
    ScopeCase c;
    c.run("struct D : A, public B, protected C { int x; };");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_TRUE(c.result.scopes[0].has_inheritance);
    ASSERT_EQ(c.result.scopes[0].bases.size(), 3u);
    EXPECT_EQ(c.result.scopes[0].bases[0].name, "A");
    EXPECT_EQ(c.result.scopes[0].bases[1].name, "B");
    EXPECT_EQ(c.result.scopes[0].bases[2].name, "C");
}

TEST(ScopeStage, VirtualInheritance_FlagsBase)
{
    ScopeCase c;
    c.run("struct D : virtual public V { int x; };");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    ASSERT_EQ(c.result.scopes[0].bases.size(), 1u);
    EXPECT_EQ(c.result.scopes[0].bases[0].name, "V");
    EXPECT_TRUE(c.result.scopes[0].bases[0].is_virtual);
}

// ─── Pragma pack ─────────────────────────────────────────────────────────────

TEST(ScopeStage, PragmaPack_Detected)
{
    ScopeCase c;
    c.run("#pragma pack(1)\n"
          "struct P { int x; };\n");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_TRUE(c.result.scopes[0].is_pragma_packed);
    EXPECT_EQ(c.result.scopes[0].pack_n, 1u);
    EXPECT_TRUE(hasDiagWithCode(c.diags.warnings, "PRAGMA_PACK_DETECTED"));
}

TEST(ScopeStage, PragmaPack_ValueN)
{
    ScopeCase c;
    c.run("#pragma pack(4)\n"
          "struct P { int x; };\n");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_TRUE(c.result.scopes[0].is_pragma_packed);
    EXPECT_EQ(c.result.scopes[0].pack_n, 4u);
}

TEST(ScopeStage, PragmaPack_PushN)
{
    ScopeCase c;
    c.run("#pragma pack(push, 2)\n"
          "struct P { int x; };\n");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_TRUE(c.result.scopes[0].is_pragma_packed);
    EXPECT_EQ(c.result.scopes[0].pack_n, 2u);
}

TEST(ScopeStage, PragmaPack_Pop_Resets)
{
    ScopeCase c;
    c.run("#pragma pack(1)\n"
          "struct A { int x; };\n"
          "#pragma pack(pop)\n"
          "struct B { int x; };\n");
    ASSERT_EQ(c.result.scopes.size(), 2u);
    EXPECT_TRUE(c.result.scopes[0].is_pragma_packed);
    EXPECT_FALSE(c.result.scopes[1].is_pragma_packed);
}

TEST(ScopeStage, PragmaPack_EmptyParens_Resets)
{
    ScopeCase c;
    c.run("#pragma pack(1)\n"
          "struct A { int x; };\n"
          "#pragma pack()\n"
          "struct B { int x; };\n");
    ASSERT_EQ(c.result.scopes.size(), 2u);
    EXPECT_TRUE(c.result.scopes[0].is_pragma_packed);
    EXPECT_FALSE(c.result.scopes[1].is_pragma_packed);
}

// ─── Packed attribute ────────────────────────────────────────────────────────

TEST(ScopeStage, GccPackedAttribute_BeforeKeyword)
{
    ScopeCase c;
    c.run("__attribute__((packed)) struct P { int x; };");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_TRUE(c.result.scopes[0].is_attribute_packed);
    EXPECT_TRUE(hasDiagWithCode(c.diags.warnings, "PACKED_ATTRIBUTE_DETECTED"));
}

TEST(ScopeStage, GccPackedAttribute_AfterKeyword)
{
    ScopeCase c;
    c.run("struct __attribute__((packed)) P { int x; };");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_TRUE(c.result.scopes[0].is_attribute_packed);
}

TEST(ScopeStage, CxxPackedAttribute_GnuNamespace)
{
    ScopeCase c;
    c.run("[[gnu::packed]] struct P { int x; };");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_TRUE(c.result.scopes[0].is_attribute_packed);
}

TEST(ScopeStage, CxxPackedAttribute_AfterKeyword)
{
    ScopeCase c;
    c.run("struct [[gnu::packed]] P { int x; };");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_TRUE(c.result.scopes[0].is_attribute_packed);
}

TEST(ScopeStage, NonPackedAttribute_NotMistaken)
{
    ScopeCase c;
    c.run("[[deprecated(\"old\")]] struct P { int x; };");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_FALSE(c.result.scopes[0].is_attribute_packed);
}

// ─── Preprocessor inside body ────────────────────────────────────────────────

TEST(ScopeStage, PreprocessorInsideBody_Tainted)
{
    ScopeCase c;
    c.run("struct S {\n"
          "    int a;\n"
          "#ifdef DEBUG\n"
          "    int b;\n"
          "#endif\n"
          "};\n");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_TRUE(c.result.scopes[0].has_preprocessor_in_body);
}

TEST(ScopeStage, NoPreprocessorInsideBody_NotTainted)
{
    ScopeCase c;
    c.run("struct S { int a; int b; };");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_FALSE(c.result.scopes[0].has_preprocessor_in_body);
}

// ─── Typedef pre-pass ────────────────────────────────────────────────────────

TEST(ScopeStage, Typedef_SinglePrimitive)
{
    ScopeCase c;
    c.run("typedef int MyInt;");
    EXPECT_EQ(c.result.typedefs.size(), 1u);
    ASSERT_EQ(c.result.typedefs.count("MyInt"), 1u);
    EXPECT_EQ(c.result.typedefs["MyInt"], PrimitiveType::INT);
}

TEST(ScopeStage, Typedef_MultiTokenPrimitive)
{
    ScopeCase c;
    c.run("typedef unsigned long long MyULL;");
    ASSERT_EQ(c.result.typedefs.count("MyULL"), 1u);
    EXPECT_EQ(c.result.typedefs["MyULL"], PrimitiveType::ULONGLONG);
}

TEST(ScopeStage, Typedef_StdintType)
{
    ScopeCase c;
    c.run("typedef uint64_t Timestamp;");
    EXPECT_EQ(c.result.typedefs["Timestamp"], PrimitiveType::UINT64);
}

TEST(ScopeStage, Typedef_PointerForm_Unresolvable)
{
    ScopeCase c;
    c.run("typedef int* IntPtr;");
    EXPECT_TRUE(c.result.typedefs.empty());
    ASSERT_EQ(c.result.unresolvable_typedefs.size(), 1u);
    EXPECT_EQ(c.result.unresolvable_typedefs[0].name, "IntPtr");
}

TEST(ScopeStage, UsingAlias_Primitive)
{
    ScopeCase c;
    c.run("using MyInt = int;");
    ASSERT_EQ(c.result.typedefs.count("MyInt"), 1u);
    EXPECT_EQ(c.result.typedefs["MyInt"], PrimitiveType::INT);
}

TEST(ScopeStage, UsingAlias_MultiToken)
{
    ScopeCase c;
    c.run("using MyULong = unsigned long;");
    ASSERT_EQ(c.result.typedefs.count("MyULong"), 1u);
    EXPECT_EQ(c.result.typedefs["MyULong"], PrimitiveType::ULONG);
}

TEST(ScopeStage, UsingAlias_NonPrimitive_Unresolvable)
{
    ScopeCase c;
    c.run("using StringList = std::vector<std::string>;");
    EXPECT_TRUE(c.result.typedefs.empty());
    EXPECT_EQ(c.result.unresolvable_typedefs.size(), 1u);
}

TEST(ScopeStage, UsingNamespace_Skipped)
{
    ScopeCase c;
    c.run("using namespace std;");
    EXPECT_TRUE(c.result.typedefs.empty());
    EXPECT_TRUE(c.result.unresolvable_typedefs.empty());
    EXPECT_TRUE(c.diags.warnings.empty());
}

TEST(ScopeStage, UsingDeclaration_Skipped)
{
    ScopeCase c;
    c.run("using std::cout;");
    EXPECT_TRUE(c.result.typedefs.empty());
    EXPECT_TRUE(c.result.unresolvable_typedefs.empty());
}

// ─── Templates (skipped in v1) ───────────────────────────────────────────────

TEST(ScopeStage, TemplateClass_Skipped)
{
    ScopeCase c;
    c.run("template<typename T> struct Container { T value; };\n"
          "struct Plain { int x; };\n");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_EQ(c.result.scopes[0].name, "Plain");
}

// ─── Function bodies don't fool the parser ───────────────────────────────────

TEST(ScopeStage, FunctionBody_DoesNotProduceScopes)
{
    ScopeCase c;
    c.run("int add(int a, int b) { return a + b; }\n"
          "struct Real { int x; };\n");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_EQ(c.result.scopes[0].name, "Real");
}

TEST(ScopeStage, ExternC_BlockTransparent)
{
    ScopeCase c;
    c.run("extern \"C\" { struct Wrapped { int x; }; }");
    ASSERT_EQ(c.result.scopes.size(), 1u);
    EXPECT_EQ(c.result.scopes[0].name, "Wrapped");
}

// ─── Combined / regression ───────────────────────────────────────────────────

TEST(ScopeStage, ComplexInput_AllArtefactsPresent)
{
    ScopeCase c;
    c.run("namespace trading {\n"
          "    typedef uint64_t OrderId;\n"
          "    using Price = double;\n"
          "    struct Position {\n"
          "        int    id;\n"
          "        double weight;\n"
          "    };\n"
          "    struct Order {\n"
          "        OrderId  id;\n"
          "        Price    px;\n"
          "        Position pos;\n"
          "    };\n"
          "}\n");
    ASSERT_EQ(c.result.scopes.size(), 2u);
    EXPECT_EQ(c.result.scopes[0].qualified_name, "trading::Position");
    EXPECT_EQ(c.result.scopes[1].qualified_name, "trading::Order");

    EXPECT_EQ(c.result.typedefs.size(), 2u);
    EXPECT_EQ(c.result.typedefs["OrderId"], PrimitiveType::UINT64);
    EXPECT_EQ(c.result.typedefs["Price"], PrimitiveType::DOUBLE);

    EXPECT_TRUE(c.diags.warnings.empty());
    EXPECT_TRUE(c.diags.errors.empty());
}
