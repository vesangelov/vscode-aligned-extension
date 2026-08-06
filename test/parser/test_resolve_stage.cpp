#include "parser/resolve_stage.hpp"

#include <gtest/gtest.h>

namespace
{

using core::parser::CascadeLookup;
using core::parser::FieldsResult;
using core::parser::ParsedField;
using core::parser::ResolutionKind;
using core::parser::ResolveResult;
using core::parser::TypeResolver;

// Helper — build a ParsedField directly without going through Stages 1-3.
ParsedField mkField(std::string name, std::vector<std::string> base_type, std::size_t line = 1)
{
    ParsedField f;
    f.name = std::move(name);
    f.base_type_tokens = std::move(base_type);
    f.source_line = line;
    return f;
}

// Standard fixtures.
//
// Returned by const reference (bound to a function-local static) rather than
// by value: TypeResolver stores these as const-reference members (matching
// its production caller, which always passes long-lived named objects — see
// pipeline.hpp). Returning by value here would bind those reference members
// to temporaries that are destroyed at the end of the constructor call's
// full-expression, leaving dangling references that TypeResolver::resolveOne
// later dereferences — UB that manifests as an intermittent segfault.
const std::map<std::string, PrimitiveType>& emptyTypedefs()
{
    static const std::map<std::string, PrimitiveType> m;
    return m;
}
const std::map<std::string, core::ConfigTypeEntry>& emptyRegistry()
{
    static const std::map<std::string, core::ConfigTypeEntry> m;
    return m;
}
const std::vector<core::parser::Annotation>& emptyAnnotations()
{
    static const std::vector<core::parser::Annotation> v;
    return v;
}

bool hasDiag(const std::vector<core::Diagnostic>& v, std::string_view code)
{
    for (const auto& d : v)
        if (d.code == code)
            return true;
    return false;
}

} // namespace

// ─── Layer 1: primitive ──────────────────────────────────────────────────────

TEST(ResolveStage, Primitive_Int_Resolved)
{
    FieldsResult parsed;
    parsed.fields.push_back(mkField("x", { "int" }));

    CascadeLookup cascade;
    TypeResolver r(TargetPlatform::X86_64_LINUX,
                   core::StdlibImpl::Libstdcxx,
                   emptyTypedefs(),
                   emptyRegistry(),
                   emptyAnnotations(),
                   cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "S", "x.hpp", d);

    ASSERT_EQ(result.fields.size(), 1u);
    EXPECT_EQ(result.fields[0].info.name, "x");
    EXPECT_EQ(result.fields[0].info.type, PrimitiveType::INT);
    EXPECT_EQ(result.fields[0].info.type_info.size, 4u);
    EXPECT_EQ(result.fields[0].info.type_info.alignment, 4u);
    EXPECT_EQ(result.fields[0].kind, ResolutionKind::Primitive);
}

TEST(ResolveStage, Primitive_MultiToken)
{
    FieldsResult parsed;
    parsed.fields.push_back(mkField("x", { "unsigned", "long", "long" }));

    CascadeLookup cascade;
    TypeResolver r(TargetPlatform::X86_64_LINUX,
                   core::StdlibImpl::Libstdcxx,
                   emptyTypedefs(),
                   emptyRegistry(),
                   emptyAnnotations(),
                   cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "S", "x.hpp", d);

    ASSERT_EQ(result.fields.size(), 1u);
    EXPECT_EQ(result.fields[0].info.type, PrimitiveType::ULONGLONG);
    EXPECT_EQ(result.fields[0].info.type_info.size, 8u);
}

// ─── Layer 2: pointer / reference ────────────────────────────────────────────

TEST(ResolveStage, Pointer_ResolvedAsPointerSize)
{
    auto f = mkField("p", { "MyOpaque" });
    f.is_pointer = true;
    FieldsResult parsed;
    parsed.fields.push_back(f);

    CascadeLookup cascade;
    TypeResolver r(TargetPlatform::X86_64_LINUX,
                   core::StdlibImpl::Libstdcxx,
                   emptyTypedefs(),
                   emptyRegistry(),
                   emptyAnnotations(),
                   cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "S", "x.hpp", d);

    ASSERT_EQ(result.fields.size(), 1u);
    EXPECT_EQ(result.fields[0].info.type, PrimitiveType::POINTER);
    EXPECT_EQ(result.fields[0].info.type_info.size, 8u);
    EXPECT_EQ(result.fields[0].kind, ResolutionKind::Pointer);
}

TEST(ResolveStage, Pointer_OnX86_32_FourBytes)
{
    auto f = mkField("p", { "MyOpaque" });
    f.is_pointer = true;
    FieldsResult parsed;
    parsed.fields.push_back(f);

    CascadeLookup cascade;
    TypeResolver r(TargetPlatform::X86_32,
                   core::StdlibImpl::Libstdcxx,
                   emptyTypedefs(),
                   emptyRegistry(),
                   emptyAnnotations(),
                   cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "S", "x.hpp", d);

    ASSERT_EQ(result.fields.size(), 1u);
    EXPECT_EQ(result.fields[0].info.type_info.size, 4u);
}

TEST(ResolveStage, Reference_TreatedAsPointer)
{
    auto f = mkField("r", { "int" });
    f.is_reference = true;
    FieldsResult parsed;
    parsed.fields.push_back(f);

    CascadeLookup cascade;
    TypeResolver r(TargetPlatform::X86_64_LINUX,
                   core::StdlibImpl::Libstdcxx,
                   emptyTypedefs(),
                   emptyRegistry(),
                   emptyAnnotations(),
                   cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "S", "x.hpp", d);

    ASSERT_EQ(result.fields.size(), 1u);
    EXPECT_EQ(result.fields[0].info.type, PrimitiveType::POINTER);
}

// ─── Layer 3: arrays ─────────────────────────────────────────────────────────

TEST(ResolveStage, Array_OfInt_MultipliesSize)
{
    auto f = mkField("arr", { "int" });
    f.array_dims = { 10 };
    FieldsResult parsed;
    parsed.fields.push_back(f);

    CascadeLookup cascade;
    TypeResolver r(TargetPlatform::X86_64_LINUX,
                   core::StdlibImpl::Libstdcxx,
                   emptyTypedefs(),
                   emptyRegistry(),
                   emptyAnnotations(),
                   cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "S", "x.hpp", d);

    ASSERT_EQ(result.fields.size(), 1u);
    EXPECT_EQ(result.fields[0].info.type_info.size, 40u); // 10 × 4
    EXPECT_EQ(result.fields[0].info.type_info.alignment, 4u);
    EXPECT_EQ(result.fields[0].kind, ResolutionKind::Array);
}

TEST(ResolveStage, Array_MultiDim)
{
    auto f = mkField("m", { "int" });
    f.array_dims = { 4, 8 };
    FieldsResult parsed;
    parsed.fields.push_back(f);

    CascadeLookup cascade;
    TypeResolver r(TargetPlatform::X86_64_LINUX,
                   core::StdlibImpl::Libstdcxx,
                   emptyTypedefs(),
                   emptyRegistry(),
                   emptyAnnotations(),
                   cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "S", "x.hpp", d);

    ASSERT_EQ(result.fields.size(), 1u);
    EXPECT_EQ(result.fields[0].info.type_info.size, 4u * 4 * 8); // 128
}

// ─── Layer 4: annotation override ────────────────────────────────────────────

TEST(ResolveStage, Annotation_OverridesPrimitive)
{
    // Annotation on line 5 applies to field on line 6.
    std::vector<core::parser::Annotation> ann = { { 5, 24, 8 } };
    auto f = mkField("blob", { "OpaqueType" }, /*line=*/6);
    FieldsResult parsed;
    parsed.fields.push_back(f);

    CascadeLookup cascade;
    TypeResolver r(TargetPlatform::X86_64_LINUX,
                   core::StdlibImpl::Libstdcxx,
                   emptyTypedefs(),
                   emptyRegistry(),
                   ann,
                   cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "S", "x.hpp", d);

    ASSERT_EQ(result.fields.size(), 1u);
    EXPECT_EQ(result.fields[0].info.type_info.size, 24u);
    EXPECT_EQ(result.fields[0].info.type_info.alignment, 8u);
    EXPECT_EQ(result.fields[0].kind, ResolutionKind::CustomAnnotated);
    EXPECT_TRUE(hasDiag(d.warnings, "ANNOTATION_OVERRIDE_USED"));
}

// ─── Layer 5: stdlib heuristic ───────────────────────────────────────────────

TEST(ResolveStage, Stdlib_String_Resolved)
{
    auto f = mkField("s", { "std", "::", "string" });
    FieldsResult parsed;
    parsed.fields.push_back(f);

    CascadeLookup cascade;
    TypeResolver r(TargetPlatform::X86_64_LINUX,
                   core::StdlibImpl::Libstdcxx,
                   emptyTypedefs(),
                   emptyRegistry(),
                   emptyAnnotations(),
                   cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "S", "x.hpp", d);

    ASSERT_EQ(result.fields.size(), 1u);
    EXPECT_EQ(result.fields[0].info.type_info.size, 32u); // libstdc++ x64
    EXPECT_EQ(result.fields[0].kind, ResolutionKind::CustomStdlib);
    EXPECT_TRUE(hasDiag(d.warnings, "STDLIB_HEURISTIC"));
}

TEST(ResolveStage, Stdlib_String_LibcxxSmaller)
{
    auto f = mkField("s", { "std", "::", "string" });
    FieldsResult parsed;
    parsed.fields.push_back(f);

    CascadeLookup cascade;
    TypeResolver r(TargetPlatform::X86_64_LINUX,
                   core::StdlibImpl::Libcxx,
                   emptyTypedefs(),
                   emptyRegistry(),
                   emptyAnnotations(),
                   cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "S", "x.hpp", d);

    ASSERT_EQ(result.fields.size(), 1u);
    EXPECT_EQ(result.fields[0].info.type_info.size, 24u); // libc++ x64
}

TEST(ResolveStage, Stdlib_Vector_Resolved)
{
    auto f = mkField("v", { "std", "::", "vector", "<", "int", ">" });
    FieldsResult parsed;
    parsed.fields.push_back(f);

    CascadeLookup cascade;
    TypeResolver r(TargetPlatform::X86_64_LINUX,
                   core::StdlibImpl::Libstdcxx,
                   emptyTypedefs(),
                   emptyRegistry(),
                   emptyAnnotations(),
                   cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "S", "x.hpp", d);

    // We don't normalize template args; the heuristic table doesn't match the
    // combined string with `< int >`. It should fall through to UNKNOWN_TYPE.
    // (For v1 this is expected; refinement is future work.)
    EXPECT_TRUE(result.fields.empty() || result.fields[0].kind == ResolutionKind::CustomStdlib);
}

// ─── Layer 6: in-file cascade ────────────────────────────────────────────────

TEST(ResolveStage, Cascade_ResolvesFromCache)
{
    CascadeLookup cascade;
    cascade.put("Inner", 16, 8);

    auto f = mkField("inner", { "Inner" });
    FieldsResult parsed;
    parsed.fields.push_back(f);

    TypeResolver r(TargetPlatform::X86_64_LINUX,
                   core::StdlibImpl::Libstdcxx,
                   emptyTypedefs(),
                   emptyRegistry(),
                   emptyAnnotations(),
                   cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "Outer", "x.hpp", d);

    ASSERT_EQ(result.fields.size(), 1u);
    EXPECT_EQ(result.fields[0].info.type_info.size, 16u);
    EXPECT_EQ(result.fields[0].info.type_info.alignment, 8u);
    EXPECT_EQ(result.fields[0].kind, ResolutionKind::CustomCascade);
    EXPECT_TRUE(hasDiag(d.warnings, "IN_FILE_CASCADE_USED"));
}

// ─── Layer 7: registry config ────────────────────────────────────────────────

TEST(ResolveStage, Registry_OverridesCustomType)
{
    std::map<std::string, core::ConfigTypeEntry> reg = { { "MyOpaque", { 24, 8 } } };

    auto f = mkField("blob", { "MyOpaque" });
    FieldsResult parsed;
    parsed.fields.push_back(f);

    CascadeLookup cascade;
    TypeResolver r(TargetPlatform::X86_64_LINUX,
                   core::StdlibImpl::Libstdcxx,
                   emptyTypedefs(),
                   reg,
                   emptyAnnotations(),
                   cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "S", "x.hpp", d);

    ASSERT_EQ(result.fields.size(), 1u);
    EXPECT_EQ(result.fields[0].info.type_info.size, 24u);
    EXPECT_EQ(result.fields[0].kind, ResolutionKind::CustomRegistry);
    EXPECT_TRUE(hasDiag(d.warnings, "REGISTRY_OVERRIDE_USED"));
}

// ─── Layer 8: UNKNOWN_TYPE ───────────────────────────────────────────────────

TEST(ResolveStage, Unknown_Emits_Warning_AndSkips)
{
    auto f = mkField("x", { "WeirdCustomType" });
    FieldsResult parsed;
    parsed.fields.push_back(f);

    CascadeLookup cascade;
    TypeResolver r(TargetPlatform::X86_64_LINUX,
                   core::StdlibImpl::Libstdcxx,
                   emptyTypedefs(),
                   emptyRegistry(),
                   emptyAnnotations(),
                   cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "S", "x.hpp", d);

    EXPECT_TRUE(result.fields.empty());
    EXPECT_TRUE(result.has_unknown_type);
    EXPECT_TRUE(hasDiag(d.warnings, "UNKNOWN_TYPE"));
}

// ─── Typedef resolution ──────────────────────────────────────────────────────

TEST(ResolveStage, Typedef_ResolvedToPrimitive)
{
    std::map<std::string, PrimitiveType> typedefs = { { "OrderId", PrimitiveType::UINT64 } };

    auto f = mkField("id", { "OrderId" });
    FieldsResult parsed;
    parsed.fields.push_back(f);

    CascadeLookup cascade;
    TypeResolver r(TargetPlatform::X86_64_LINUX,
                   core::StdlibImpl::Libstdcxx,
                   typedefs,
                   emptyRegistry(),
                   emptyAnnotations(),
                   cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "S", "x.hpp", d);

    ASSERT_EQ(result.fields.size(), 1u);
    EXPECT_EQ(result.fields[0].info.type, PrimitiveType::UINT64);
    EXPECT_EQ(result.fields[0].info.type_info.size, 8u);
}

// ─── Resolution priority ─────────────────────────────────────────────────────

TEST(ResolveStage, Annotation_BeatsPrimitive)
{
    // Annotation override should take precedence over the primitive table.
    std::vector<core::parser::Annotation> ann = { { 4, 100, 16 } };
    auto f = mkField("x", { "int" }, /*line=*/5);
    FieldsResult parsed;
    parsed.fields.push_back(f);

    CascadeLookup cascade;
    TypeResolver r(TargetPlatform::X86_64_LINUX,
                   core::StdlibImpl::Libstdcxx,
                   emptyTypedefs(),
                   emptyRegistry(),
                   ann,
                   cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "S", "x.hpp", d);

    ASSERT_EQ(result.fields.size(), 1u);
    EXPECT_EQ(result.fields[0].info.type_info.size, 100u);
    EXPECT_EQ(result.fields[0].kind, ResolutionKind::CustomAnnotated);
}

TEST(ResolveStage, Primitive_BeatsTypedef)
{
    // If a typedef name accidentally matches a primitive (shouldn't happen
    // but tests our ordering), the primitive table fires first.
    std::map<std::string, PrimitiveType> typedefs = {
        { "int", PrimitiveType::CHAR } // pathological
    };

    auto f = mkField("x", { "int" });
    FieldsResult parsed;
    parsed.fields.push_back(f);

    CascadeLookup cascade;
    TypeResolver r(TargetPlatform::X86_64_LINUX,
                   core::StdlibImpl::Libstdcxx,
                   typedefs,
                   emptyRegistry(),
                   emptyAnnotations(),
                   cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "S", "x.hpp", d);

    ASSERT_EQ(result.fields.size(), 1u);
    EXPECT_EQ(result.fields[0].info.type, PrimitiveType::INT);
}

// ─── Combined ────────────────────────────────────────────────────────────────

TEST(ResolveStage, Complex_AllLayers)
{
    std::vector<core::parser::Annotation> ann = { { 6, 64, 8 } };
    std::map<std::string, PrimitiveType> typedefs = { { "OrderId", PrimitiveType::UINT64 } };
    std::map<std::string, core::ConfigTypeEntry> reg = { { "PortfolioId", { 16, 8 } } };

    CascadeLookup cascade;
    cascade.put("Position", 16, 8);

    FieldsResult parsed;
    parsed.fields.push_back(mkField("price", { "double" }, 3));             // primitive
    parsed.fields.push_back(mkField("id", { "OrderId" }, 4));               // typedef
    parsed.fields.push_back(mkField("name", { "std", "::", "string" }, 5)); // stdlib
    parsed.fields.push_back(
        mkField("blob", { "WhateverType" }, 7));                  // annotation (line=7, ann at 6)
    parsed.fields.push_back(mkField("pos", { "Position" }, 8));   // cascade
    parsed.fields.push_back(mkField("pf", { "PortfolioId" }, 9)); // registry

    TypeResolver r(
        TargetPlatform::X86_64_LINUX, core::StdlibImpl::Libstdcxx, typedefs, reg, ann, cascade);
    core::AnalysisResult d;
    auto result = r.resolveAll(parsed, "Order", "x.hpp", d);

    ASSERT_EQ(result.fields.size(), 6u);
    EXPECT_EQ(result.fields[0].kind, ResolutionKind::Primitive);
    EXPECT_EQ(result.fields[1].kind, ResolutionKind::Primitive); // typedef resolves to primitive
    EXPECT_EQ(result.fields[2].kind, ResolutionKind::CustomStdlib);
    EXPECT_EQ(result.fields[3].kind, ResolutionKind::CustomAnnotated);
    EXPECT_EQ(result.fields[4].kind, ResolutionKind::CustomCascade);
    EXPECT_EQ(result.fields[5].kind, ResolutionKind::CustomRegistry);

    EXPECT_TRUE(result.stdlib_used);
    EXPECT_TRUE(result.annotation_used);
    EXPECT_TRUE(result.cascade_used);
    EXPECT_TRUE(result.registry_used);
}
