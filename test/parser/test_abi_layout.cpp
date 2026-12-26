// Differential test: the lightweight parser versus the compiler building it.
//
// Restricted to x86-64 Linux with libstdc++, because the corpus uses standard
// library types whose size depends on the implementation.

#include <gtest/gtest.h>

#if defined(__linux__) && defined(__x86_64__)
#include <version>
#endif

#if defined(__linux__) && defined(__x86_64__) && defined(__GLIBCXX__)

#include "parser/pipeline.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#if defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wpragmas"
#pragma GCC diagnostic ignored "-Wattributes"
#endif

#include "../fixtures/abi/structs.hpp"

namespace
{

struct Expected
{
    const char* name;
    std::size_t size;
    std::size_t alignment;
};

#define ABI_ENTRY(T)                                                                               \
    Expected                                                                                       \
    {                                                                                              \
#T, sizeof(T), alignof(T)                                                                  \
    }

const std::vector<Expected> kExpected = {
    ABI_ENTRY(Vec3),      ABI_ENTRY(HasVec),    ABI_ENTRY(HasStr),    ABI_ENTRY(MacroArr),
    ABI_ENTRY(ConstArr),  ABI_ENTRY(ExprArr),   ABI_ENTRY(EnumF),     ABI_ENTRY(NestedRef),
    ABI_ENTRY(FinalS),    ABI_ENTRY(Trail),     ABI_ENTRY(AlignF),    ABI_ENTRY(AlignS),
    ABI_ENTRY(Node),      ABI_ENTRY(UseStruct), ABI_ENTRY(B4),        ABI_ENTRY(D4),
    ABI_ENTRY(BraceInit), ABI_ENTRY(Wch),       ABI_ENTRY(Arr),       ABI_ENTRY(Opt),
    ABI_ENTRY(At),        ABI_ENTRY(PtrArr),    ABI_ENTRY(ConstPtr),  ABI_ENTRY(FnArr),
    ABI_ENTRY(BF),        ABI_ENTRY(BF2),       ABI_ENTRY(BF3),       ABI_ENTRY(Anon),
    ABI_ENTRY(Anon2),     ABI_ENTRY(Empty),     ABI_ENTRY(HasEmpty),  ABI_ENTRY(Rv),
    ABI_ENTRY(TdN),       ABI_ENTRY(UseTd),     ABI_ENTRY(UseAlias),  ABI_ENTRY(Ld),
    ABI_ENTRY(Op),        ABI_ENTRY(Vd),        ABI_ENTRY(Flex),      ABI_ENTRY(AfterTpl),
    ABI_ENTRY(AfterFn),   ABI_ENTRY(PolyBase),  ABI_ENTRY(D1),        ABI_ENTRY(D2),
    ABI_ENTRY(NonPoly),   ABI_ENTRY(D3),        ABI_ENTRY(WithCtor),  ABI_ENTRY(D4b),
    ABI_ENTRY(D5),        ABI_ENTRY(EmptyB),    ABI_ENTRY(D6),        ABI_ENTRY(D7),
    ABI_ENTRY(PrivB),     ABI_ENTRY(D8),        ABI_ENTRY(D9),        ABI_ENTRY(Exported),
    ABI_ENTRY(Std1),      ABI_ENTRY(Std2),      ABI_ENTRY(Std3),      ABI_ENTRY(Std4),
    ABI_ENTRY(Std5),      ABI_ENTRY(Std6),      ABI_ENTRY(Std7),      ABI_ENTRY(Pad),
    ABI_ENTRY(Pad2),      ABI_ENTRY(MemFn),     ABI_ENTRY(Qt),        ABI_ENTRY(Multi),
    ABI_ENTRY(NestU),     ABI_ENTRY(InnerVirt), ABI_ENTRY(InnerEnum), ABI_ENTRY(UseNs),
    ABI_ENTRY(BfA),       ABI_ENTRY(BfB),       ABI_ENTRY(BfC),       ABI_ENTRY(BfD),
    ABI_ENTRY(BfE),       ABI_ENTRY(PkB),       ABI_ENTRY(Alg),       ABI_ENTRY(Alg2),
    ABI_ENTRY(Alg3),      ABI_ENTRY(Pk1),       ABI_ENTRY(Pk2),       ABI_ENTRY(Pk1b),
    ABI_ENTRY(NoPk),      ABI_ENTRY(Un),        ABI_ENTRY(Big),       ABI_ENTRY(TagX),
    ABI_ENTRY(UseTds),    ABI_ENTRY(UseUs),     ABI_ENTRY(Fin),       ABI_ENTRY(UseFwd),
    ABI_ENTRY(TdAnon),
};

std::string readCorpus()
{
    std::ifstream f(STRUCT_ALIGN_ABI_CORPUS);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

const core::AnalysisResult& analysis()
{
    static const core::AnalysisResult result = []
    {
        core::Config cfg;
        cfg.platform = TargetPlatform::X86_64_LINUX;
        cfg.stdlib_impl = core::StdlibImpl::Libstdcxx;
        return core::parser::analyzeSource(readCorpus(), "structs.hpp", cfg);
    }();
    return result;
}

} // namespace

TEST(AbiLayout, MatchesCompiler)
{
    const auto& structs = analysis().structs;
    EXPECT_TRUE(analysis().errors.empty());
    for (const auto& e : kExpected)
    {
        const auto it = std::find_if(
            structs.begin(), structs.end(), [&](const auto& s) { return s.name == e.name; });
        if (it == structs.end())
        {
            ADD_FAILURE() << e.name << " was not analyzed";
            continue;
        }
        EXPECT_FALSE(it->is_partial) << e.name;
        EXPECT_EQ(it->original.total_size, e.size) << e.name;
        EXPECT_EQ(it->original.total_alignment, e.alignment) << e.name;
    }
}

// Every reported line must point at the member in the FILE, not in the struct.
TEST(AbiLayout, SourceLinesPointAtMembers)
{
    std::vector<std::string> lines;
    std::istringstream in(readCorpus());
    for (std::string l; std::getline(in, l);)
        lines.push_back(l);

    for (const auto& s : analysis().structs)
        for (const auto& f : s.original.fields)
        {
            if (f.kind == "vtable" || f.kind == "base" || f.name[0] == '<')
                continue;
            ASSERT_TRUE(f.source_line && f.source_end_line) << s.name << "::" << f.name;
            bool found = false;
            for (std::size_t l = *f.source_line; l <= *f.source_end_line; ++l)
                found = found || lines.at(l - 1).find(f.name) != std::string::npos;
            EXPECT_TRUE(found) << s.name << "::" << f.name << " at line " << *f.source_line;
        }
}

// Expected sizes come from `clang++ --target=x86_64-pc-windows-msvc`.
TEST(AbiLayout, MsvcVtablePointerWithOverAlignedMembers)
{
    core::Config cfg;
    cfg.platform = TargetPlatform::X86_64_WINDOWS;
    const auto result =
        core::parser::analyzeSource("struct alignas(64) A { int x; };\n"
                                    "struct M { virtual void f(); char c; A a; };\n"
                                    "struct alignas(64) C { virtual void f(); char c; };\n",
                                    "msvc.hpp",
                                    cfg);
    ASSERT_EQ(result.structs.size(), 3u);
    const auto& m = result.structs[1].original;
    EXPECT_EQ(m.total_size, 192u);
    EXPECT_EQ(m.fields.at(0).size, 8u);
    EXPECT_EQ(m.fields.at(1).offset, 64u);
    EXPECT_EQ(result.structs[2].original.total_size, 64u);
}

#endif
