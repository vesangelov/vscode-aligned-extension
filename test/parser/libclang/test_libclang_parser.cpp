#include "core/config.hpp"

#include "parser/libclang/libclang_parser.hpp"

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <random>
#include <string>

namespace fs = std::filesystem;

namespace
{

class LibClangParserTest : public ::testing::Test
{
protected:
    fs::path temp_dir;

    void SetUp() override
    {
        std::random_device rd;
        const std::string suffix = std::to_string(rd()) + "-" +
                                   ::testing::UnitTest::GetInstance()->current_test_info()->name();
        temp_dir = fs::temp_directory_path() / ("struct-align-libclang-" + suffix);
        fs::create_directories(temp_dir);
    }

    void TearDown() override
    {
        std::error_code ec;
        fs::remove_all(temp_dir, ec);
    }

    fs::path writeHeader(const std::string& name, const std::string& body)
    {
        fs::path p = temp_dir / name;
        std::ofstream f(p);
        f << body;
        return p;
    }

    core::Config defaultConfig() const
    {
        core::Config c;
        c.platform = TargetPlatform::X86_64_LINUX;
        c.stdlib_impl = core::StdlibImpl::Libstdcxx;
        c.variant = core::Variant::Libclang;
        c.output.padding_percentage_threshold = 5.0;
        return c;
    }
};

} // namespace

// ─── Sanity ──────────────────────────────────────────────────────────────────

TEST_F(LibClangParserTest, LibclangVersion_NonEmpty)
{
    const auto v = core::parser::libclang::libclangVersion();
    EXPECT_FALSE(v.empty());
}

// ─── Happy path: simple struct with wasted padding ───────────────────────────

TEST_F(LibClangParserTest, SimpleStruct_Optimisable)
{
    auto path = writeHeader("simple.hpp", R"(
        struct Order {
            char     order_type;
            double   price;
            unsigned int quantity;
            unsigned long long order_id;
        };
    )");

    const auto r = core::parser::libclang::parseFile(path, defaultConfig());

    ASSERT_TRUE(r.errors.empty()) << r.errors.front().message;
    ASSERT_EQ(r.structs.size(), 1u);
    const auto& s = r.structs[0];
    EXPECT_EQ(s.name, "Order");
    EXPECT_EQ(s.kind, "struct");
    EXPECT_EQ(s.original.total_size, 32u);
    EXPECT_GT(s.original.total_padding, 0u);
    ASSERT_TRUE(s.bytes_saved.has_value());
    EXPECT_GT(*s.bytes_saved, 0u);
    ASSERT_TRUE(s.suggested_order.has_value());
    EXPECT_EQ(s.suggested_order->size(), 4u);
}

// ─── Generator variant must match ───────────────────────────────────────────

TEST_F(LibClangParserTest, GeneratorVariant_Libclang)
{
    auto path = writeHeader("g.hpp", "struct S { int x; };");
    const auto r = core::parser::libclang::parseFile(path, defaultConfig());
    EXPECT_EQ(r.generator.variant, "libclang");
}

// ─── Bitfield suppresses optimisation ───────────────────────────────────────

TEST_F(LibClangParserTest, Bitfield_SuppressesOptimisation)
{
    auto path = writeHeader("bf.hpp", R"(
        struct Flags {
            unsigned int mode : 4;
            unsigned int dirty : 1;
            int payload;
        };
    )");

    const auto r = core::parser::libclang::parseFile(path, defaultConfig());

    ASSERT_FALSE(r.structs.empty());
    const auto& s = r.structs[0];
    EXPECT_FALSE(s.optimized.has_value());
    EXPECT_FALSE(s.bytes_saved.has_value());

    bool saw_bitfield_diag = false;
    for (const auto& d : r.warnings)
        if (d.code == "BITFIELD_DETECTED")
            saw_bitfield_diag = true;
    EXPECT_TRUE(saw_bitfield_diag);
}

// ─── Virtual method makes struct polymorphic; suppresses optimisation ───────

TEST_F(LibClangParserTest, VirtualMethod_SuppressesOptimisation)
{
    auto path = writeHeader("poly.hpp", R"(
        struct Poly {
            int x;
            virtual void foo();
            int y;
        };
    )");

    const auto r = core::parser::libclang::parseFile(path, defaultConfig());

    ASSERT_FALSE(r.structs.empty());
    EXPECT_FALSE(r.structs[0].optimized.has_value());

    bool saw_virtual_diag = false;
    for (const auto& d : r.warnings)
        if (d.code == "VIRTUAL_METHOD_DETECTED")
            saw_virtual_diag = true;
    EXPECT_TRUE(saw_virtual_diag);
}

// ─── Single non-virtual inheritance: modeled silently via __base ───────────
// (ADR-0012 — resolvable single non-virtual base is synthesised as a pinned
// `__base` field; no diagnostic is emitted for this case.)

TEST_F(LibClangParserTest, SingleInheritance_SynthesizesBaseField)
{
    auto path = writeHeader("inh.hpp", R"(
        struct Base { int b; };
        struct Derived : Base { int d; };
    )");

    const auto r = core::parser::libclang::parseFile(path, defaultConfig());

    ASSERT_GE(r.structs.size(), 2u);
    const auto& derived = r.structs[1];
    ASSERT_FALSE(derived.original.fields.empty());
    EXPECT_EQ(derived.original.fields[0].name, "__base");
    EXPECT_EQ(derived.original.fields[0].kind, "base");

    for (const auto& d : r.warnings)
    {
        EXPECT_NE(d.code, "INHERITANCE_UNSUPPORTED");
        EXPECT_NE(d.code, "INHERITANCE_IGNORED");
    }
}

// ─── Multiple inheritance: unsupported, emits warning, not modeled ─────────

TEST_F(LibClangParserTest, MultipleInheritance_EmitsUnsupportedWarning)
{
    auto path = writeHeader("multi_inh.hpp", R"(
        struct BaseA { int a; };
        struct BaseB { int b; };
        struct Derived : BaseA, BaseB { int d; };
    )");

    const auto r = core::parser::libclang::parseFile(path, defaultConfig());

    ASSERT_GE(r.structs.size(), 3u);
    bool saw_inheritance_diag = false;
    for (const auto& d : r.warnings)
        if (d.code == "INHERITANCE_UNSUPPORTED")
            saw_inheritance_diag = true;
    EXPECT_TRUE(saw_inheritance_diag);
}

// ─── Parse error: malformed source ──────────────────────────────────────────

TEST_F(LibClangParserTest, MalformedSource_EmitsParseError)
{
    auto path = writeHeader("bad.hpp", "struct { int x; }"); // missing name + semi

    const auto r = core::parser::libclang::parseFile(path, defaultConfig());
    // libclang is permissive — KeepGoing makes it report errors but still
    // return a (possibly partial) TU. Either errors are non-empty, or no
    // structs were extracted.
    EXPECT_TRUE(!r.errors.empty() || r.structs.empty() || !r.warnings.empty());
}

// ─── Custom types resolve correctly (no UNKNOWN_TYPE) ───────────────────────

TEST_F(LibClangParserTest, CustomType_ResolvesViaLibclang)
{
    auto path = writeHeader("custom.hpp", R"(
        struct Inner { int x; double y; };
        struct Outer {
            int    a;
            Inner  inner;
            char   c;
        };
    )");

    const auto r = core::parser::libclang::parseFile(path, defaultConfig());

    bool saw_unknown_type = false;
    for (const auto& d : r.warnings)
        if (d.code == "UNKNOWN_TYPE")
            saw_unknown_type = true;
    EXPECT_FALSE(saw_unknown_type) << "libclang should resolve in-file types";

    ASSERT_GE(r.structs.size(), 2u);
}

// ─── v1.2.0 regressions ──────────────────────────────────────────────────────

TEST_F(LibClangParserTest, HeaderStructs_NotReportedForMainFile)
{
    writeHeader("dep.hpp", "struct FromHeader { char a; double b; char c; };\n");
    auto path = writeHeader("main.cpp", "#include \"dep.hpp\"\nstruct Mine { FromHeader h; };\n");

    const auto r = core::parser::libclang::parseFile(path, defaultConfig());

    ASSERT_EQ(r.structs.size(), 1u);
    EXPECT_EQ(r.structs[0].name, "Mine");
    EXPECT_EQ(r.structs[0].original.total_size, 24u);
}

TEST_F(LibClangParserTest, PackedStruct_NoReorderSuggested)
{
    auto path = writeHeader(
        "packed.hpp", "struct __attribute__((packed)) P { char a; double b; short c; char d; };\n");

    const auto r = core::parser::libclang::parseFile(path, defaultConfig());

    ASSERT_EQ(r.structs.size(), 1u);
    EXPECT_EQ(r.structs[0].original.total_size, 12u);
    EXPECT_FALSE(r.structs[0].bytes_saved.has_value());
}

TEST_F(LibClangParserTest, ReferenceMember_CountsAsPointer)
{
    auto path = writeHeader("ref.hpp", "struct Big { char x[100]; };\nstruct R { Big& r; };\n");

    const auto r = core::parser::libclang::parseFile(path, defaultConfig());

    ASSERT_EQ(r.structs.size(), 2u);
    EXPECT_EQ(r.structs[1].original.fields.at(0).size, 8u);
}

TEST_F(LibClangParserTest, TargetPlatform_IsHonoured)
{
    auto path = writeHeader("long.hpp", "struct L { long v; };\n");
    auto cfg = defaultConfig();
    cfg.platform = TargetPlatform::X86_64_WINDOWS;

    const auto r = core::parser::libclang::parseFile(path, cfg);

    ASSERT_EQ(r.structs.size(), 1u);
    EXPECT_EQ(r.structs[0].original.total_size, 4u);
}
