#include "core/analysis_result.hpp"
#include "core/config.hpp"
#include "core/layout_engine.hpp"
#include "core/optimizer.hpp"
#include "core/reporter.hpp"
#include "core/types.hpp"

#include "parser/field_stage.hpp"
#include "parser/lex_stage.hpp"
#include "parser/pipeline.hpp"
#include "parser/resolve_stage.hpp"
#include "parser/scope_stage.hpp"

#include <chrono>
#include <cstddef>
#include <gtest/gtest.h>
#include <string>
#include <vector>

// Benchmark suite — ADR-0010 §"Implementation rules" performance budgets.
//
// Targets per the spec:
//   * Stage-level (parser only):   ≤ 5 ms / KB
//   * End-to-end (5 KB representative source): ≤ 20 ms
//
// These thresholds are tight for a dev laptop in release mode. CI runners
// (shared VMs) are typically 2-5x slower. The actual assertions below use
// generous upper bounds that catch egregious regressions (10x+) without
// flaking on slow shared hardware. The real numbers are logged as
// GTEST_LOG_(INFO) so the CI dashboard can track trends and a follow-up
// PR can tighten gates once the baseline is observed.

namespace
{

using clock_t = std::chrono::steady_clock;

// Build a synthetic C++ source approximately `target_bytes` in size by
// repeating a realistic struct with mixed primitives and stdlib references.
std::string generateSource(std::size_t target_bytes)
{
    std::string out;
    out.reserve(target_bytes + 256);

    int n = 0;
    while (out.size() < target_bytes)
    {
        const std::string idx = std::to_string(n++);
        out += "struct Order" + idx + " {\n";
        out += "    char     order_type;\n";
        out += "    double   price;\n";
        out += "    uint32_t quantity;\n";
        out += "    char     status;\n";
        out += "    uint64_t order_id;\n";
        out += "    uint16_t venue_id;\n";
        out += "    double   timestamp;\n";
        out += "    int      flags;\n";
        out += "};\n\n";
    }
    return out;
}

template <typename Fn>
double measureMs(Fn&& fn, int iterations)
{
    const auto t0 = clock_t::now();
    for (int i = 0; i < iterations; ++i)
        fn();
    const auto t1 = clock_t::now();
    return std::chrono::duration<double, std::milli>(t1 - t0).count() / iterations;
}

core::Config defaultBenchConfig()
{
    core::Config cfg;
    cfg.platform = TargetPlatform::X86_64_LINUX;
    cfg.stdlib_impl = core::StdlibImpl::Libstdcxx;
    cfg.variant = core::Variant::Lightweight;
    cfg.output.format = core::OutputFormat::Json;
    return cfg;
}

} // namespace

// ─── Parser-stages-only benchmarks (no optimize / no JSON) ───────────────────

TEST(Benchmark, ParseStages_1KB)
{
    const std::string source = generateSource(1024);
    const std::size_t kb = (source.size() + 1023) / 1024;
    const auto cfg = defaultBenchConfig();

    // Warmup
    for (int i = 0; i < 3; ++i)
    {
        core::AnalysisResult d;
        auto lex = core::parser::lexicalPreprocess(source, "bench.hpp", d);
        auto scopes = core::parser::discoverScopes(lex.clean_source, "bench.hpp", d);
        core::parser::CascadeLookup cascade;
        for (auto& scope : scopes.scopes)
        {
            auto fields = core::parser::classifyFields(lex.clean_source, scope, "bench.hpp", d);
            core::parser::TypeResolver r(cfg.platform,
                                         cfg.stdlib_impl,
                                         scopes.typedefs,
                                         cfg.types,
                                         lex.annotations,
                                         cascade);
            (void)r.resolveAll(fields, scope.name, "bench.hpp", d);
        }
    }

    const double ms = measureMs(
        [&]()
        {
            core::AnalysisResult d;
            auto lex = core::parser::lexicalPreprocess(source, "bench.hpp", d);
            auto scopes = core::parser::discoverScopes(lex.clean_source, "bench.hpp", d);
            core::parser::CascadeLookup cascade;
            for (auto& scope : scopes.scopes)
            {
                auto fields = core::parser::classifyFields(lex.clean_source, scope, "bench.hpp", d);
                core::parser::TypeResolver r(cfg.platform,
                                             cfg.stdlib_impl,
                                             scopes.typedefs,
                                             cfg.types,
                                             lex.annotations,
                                             cascade);
                (void)r.resolveAll(fields, scope.name, "bench.hpp", d);
            }
        },
        100);

    const double per_kb = ms / static_cast<double>(kb);
    GTEST_LOG_(INFO) << "ParseStages 1KB: " << ms << " ms (" << per_kb << " ms/KB, "
                     << source.size() << " bytes input)";

    // Generous CI bound: 10x the dev target of 5 ms/KB.
    EXPECT_LT(per_kb, 50.0) << "Parser perf regression: " << per_kb
                            << " ms/KB (ADR-0010 target: 5)";
}

TEST(Benchmark, ParseStages_5KB)
{
    const std::string source = generateSource(5 * 1024);
    const std::size_t kb = (source.size() + 1023) / 1024;
    const auto cfg = defaultBenchConfig();

    for (int i = 0; i < 3; ++i)
    {
        core::AnalysisResult d;
        auto lex = core::parser::lexicalPreprocess(source, "bench.hpp", d);
        auto scopes = core::parser::discoverScopes(lex.clean_source, "bench.hpp", d);
        core::parser::CascadeLookup cascade;
        for (auto& scope : scopes.scopes)
        {
            auto fields = core::parser::classifyFields(lex.clean_source, scope, "bench.hpp", d);
            core::parser::TypeResolver r(cfg.platform,
                                         cfg.stdlib_impl,
                                         scopes.typedefs,
                                         cfg.types,
                                         lex.annotations,
                                         cascade);
            (void)r.resolveAll(fields, scope.name, "bench.hpp", d);
        }
    }

    const double ms = measureMs(
        [&]()
        {
            core::AnalysisResult d;
            auto lex = core::parser::lexicalPreprocess(source, "bench.hpp", d);
            auto scopes = core::parser::discoverScopes(lex.clean_source, "bench.hpp", d);
            core::parser::CascadeLookup cascade;
            for (auto& scope : scopes.scopes)
            {
                auto fields = core::parser::classifyFields(lex.clean_source, scope, "bench.hpp", d);
                core::parser::TypeResolver r(cfg.platform,
                                             cfg.stdlib_impl,
                                             scopes.typedefs,
                                             cfg.types,
                                             lex.annotations,
                                             cascade);
                (void)r.resolveAll(fields, scope.name, "bench.hpp", d);
            }
        },
        50);

    const double per_kb = ms / static_cast<double>(kb);
    GTEST_LOG_(INFO) << "ParseStages 5KB: " << ms << " ms (" << per_kb << " ms/KB, "
                     << source.size() << " bytes input)";

    EXPECT_LT(per_kb, 50.0) << "Parser perf regression: " << per_kb
                            << " ms/KB (ADR-0010 target: 5)";
}

// ─── End-to-end benchmarks (analyze + JSON serialize) ────────────────────────

TEST(Benchmark, EndToEnd_5KB)
{
    const std::string source = generateSource(5 * 1024);
    const auto cfg = defaultBenchConfig();

    for (int i = 0; i < 3; ++i)
    {
        auto result = core::parser::analyzeSource(source, "bench.hpp", cfg);
        (void)core::toJson(result);
    }

    const double ms = measureMs(
        [&]()
        {
            auto result = core::parser::analyzeSource(source, "bench.hpp", cfg);
            (void)core::toJson(result);
        },
        50);

    GTEST_LOG_(INFO) << "EndToEnd 5KB: " << ms << " ms (" << source.size() << " bytes input)";

    // ADR-0010 target: ≤ 20 ms. Generous CI bound: 10x.
    EXPECT_LT(ms, 200.0) << "End-to-end perf regression: " << ms << " ms (ADR-0010 target: 20)";
}

TEST(Benchmark, EndToEnd_20KB)
{
    const std::string source = generateSource(20 * 1024);
    const auto cfg = defaultBenchConfig();

    for (int i = 0; i < 2; ++i)
    {
        auto result = core::parser::analyzeSource(source, "bench.hpp", cfg);
        (void)core::toJson(result);
    }

    const double ms = measureMs(
        [&]()
        {
            auto result = core::parser::analyzeSource(source, "bench.hpp", cfg);
            (void)core::toJson(result);
        },
        20);

    GTEST_LOG_(INFO) << "EndToEnd 20KB: " << ms << " ms (" << source.size() << " bytes input)";

    // Linear-ish scaling expected — 4x the 5KB budget.
    EXPECT_LT(ms, 800.0) << "End-to-end 20KB perf regression: " << ms << " ms";
}

// ─── Stage 1 isolated — lexical preprocessing pure cost ──────────────────────

TEST(Benchmark, LexStage_5KB)
{
    const std::string source = generateSource(5 * 1024);
    const std::size_t kb = (source.size() + 1023) / 1024;

    for (int i = 0; i < 5; ++i)
    {
        core::AnalysisResult d;
        (void)core::parser::lexicalPreprocess(source, "bench.hpp", d);
    }

    const double ms = measureMs(
        [&]()
        {
            core::AnalysisResult d;
            (void)core::parser::lexicalPreprocess(source, "bench.hpp", d);
        },
        200);

    const double per_kb = ms / static_cast<double>(kb);
    GTEST_LOG_(INFO) << "LexStage 5KB: " << ms << " ms (" << per_kb << " ms/KB)";

    // Lex alone should be much faster than full parse — generous 10 ms/KB.
    EXPECT_LT(per_kb, 10.0) << "Lex perf regression: " << per_kb << " ms/KB";
}
