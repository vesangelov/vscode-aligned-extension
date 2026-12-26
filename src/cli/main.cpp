#include "core/analysis_result.hpp"
#include "core/config.hpp"
#include "core/diagnostic.hpp"
#include "core/reporter.hpp"

#include "parser/pipeline.hpp"

#include "cli/config_loader.hpp"
#include "cli/parse_cache.hpp"

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifdef STRUCT_ALIGN_HAS_LIBCLANG
#include "parser/libclang/libclang_parser.hpp"
#endif

namespace
{

constexpr std::string_view kVersion = core::kProjectVersion;

void printHelp()
{
    std::cout << "Usage: struct-align [options] <input-file>\n"
                 "\n"
                 "Analyze C/C++ struct layout and suggest optimal field reordering.\n"
                 "\n"
                 "Options:\n"
                 "  --platform=<p>       x86_64-linux | x86_64-windows | x86_32\n"
                 "  --variant=<v>        lightweight (default) | libclang\n"
                 "  --stdlib-impl=<i>    libstdcxx | libcxx | msvc-stl\n"
                 "  --json               Emit machine-readable JSON to stdout\n"
                 "  --threshold=<n>      Padding percentage threshold (default 5)\n"
                 "  --log-level=<l>      trace | debug | info | warn | error | off\n"
                 "  --config=<path>      Explicit project config file path\n"
                 "  --no-config          Skip project and user config files\n"
                 "  --type Name=size,align\n"
                 "                       Register a custom type via CLI\n"
                 "  --libclang-path=<p>  Override libclang location (Variant B only)\n"
                 "  --compile-commands=<p>\n"
                 "                       Path to compile_commands.json (Variant B only)\n"
                 "  --timeout=<sec>      libclang parse timeout (default 5)\n"
                 "  --cache              Enable disk cache for Variant B JSON output\n"
                 "  --no-cache           Disable disk cache (overrides config)\n"
                 "  --cache-dir=<path>   Cache directory (default: OS-specific)\n"
                 "  --strict             Exit non-zero if any struct has reorder savings\n"
                 "                       (designed for pre-commit / CI gates)\n"
                 "  --help               Print this help and exit\n"
                 "  --version            Print version and exit\n";
}

core::Diagnostic makeIoError(const std::string& msg, const std::string& file)
{
    core::Diagnostic d;
    d.code = "IO_ERROR";
    d.severity = core::Severity::Error;
    d.message = msg;
    d.location.file = file;
    d.location.line = 0;
    d.location.column = 0;
    return d;
}

// Returns true if `strict` is set AND at least one struct has a reorder
// opportunity (i.e., `bytes_saved > 0`). The pipeline only populates
// bytes_saved when padding ≥ threshold, so this naturally honors
// `output.padding_percentage_threshold` without re-checking it here.
bool hasStrictFailure(const core::AnalysisResult& result)
{
    return std::any_of(result.structs.begin(),
                       result.structs.end(),
                       [](const core::StructAnalysis& s)
                       { return s.bytes_saved.has_value() && *s.bytes_saved > 0; });
}

int emit(const core::AnalysisResult& result, const core::OutputConfig& output)
{
    if (output.format == core::OutputFormat::Json)
        std::cout << core::toJson(result) << '\n';
    else
        std::cout << core::toText(result);
    if (!result.errors.empty())
        return 1;
    if (output.strict && hasStrictFailure(result))
        return 1;
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    try
    {
        core::AnalysisResult pre_diags;
        std::optional<std::string> input_file;
        auto sources = cli::parseCliArgs(argc, argv, input_file, pre_diags);

        if (sources.cli_overrides.count("help"))
        {
            printHelp();
            return 0;
        }
        if (sources.cli_overrides.count("version"))
        {
            std::cout << "struct-align " << kVersion << '\n';
            return 0;
        }

        if (!input_file.has_value())
        {
            std::cerr << "error: no input file (try --help)\n";
            return 1;
        }

        // Seed walk-up search at the input file's directory.
        sources.walk_start_dir = std::filesystem::path(*input_file).parent_path().string();

        // Layer 1-5 cascade.
        const auto host = cli::detectHost();
        const auto config = cli::loadConfig(sources, host, pre_diags);

        // Read the input file.
        std::ifstream f(*input_file);
        if (!f.is_open())
        {
            core::AnalysisResult r;
            r.platform = std::string(toString(config.platform));
            r.input.file = *input_file;
            r.warnings = std::move(pre_diags.warnings);
            r.errors = std::move(pre_diags.errors);
            r.errors.push_back(makeIoError("Cannot open input file: " + *input_file, *input_file));
            return emit(r, config.output);
        }
        std::stringstream ss;
        ss << f.rdbuf();
        const std::string source = ss.str();

        // Cache key prerequisites — only meaningful for libclang + JSON output
        // with no pre-pipeline diagnostics (those alter the emitted payload,
        // so caching it would lose them on the next hit).
        const bool cache_eligible = config.cache.enabled &&
                                    config.variant == core::Variant::Libclang &&
                                    config.output.format == core::OutputFormat::Json &&
                                    pre_diags.warnings.empty() && pre_diags.errors.empty();
        std::optional<std::filesystem::path> cache_dir_resolved;
        std::optional<cli::cache::CacheKey> cache_key;
        if (cache_eligible)
        {
            cli::cache::CacheKey key;
            key.input = *input_file;
            if (config.libclang.compile_commands.has_value())
                key.compile_commands = *config.libclang.compile_commands;
            key.config_hash = cli::cache::hashConfig(config);
            key.version_salt = std::string("sa-").append(kVersion).append(";libclang");
            cache_key = key;
            const std::filesystem::path explicit_dir =
                config.cache.dir.has_value() ? std::filesystem::path(*config.cache.dir)
                                             : std::filesystem::path{};
            cache_dir_resolved = cli::cache::resolveCacheDir(explicit_dir);

            if (auto hit = cli::cache::lookupJson(*cache_dir_resolved, *cache_key); hit)
            {
                std::cout << *hit << '\n';
                // On --strict, the cached JSON must still be scanned for reorder
                // savings; otherwise a stale "wasteful" struct in the cache
                // would silently pass the gate.
                if (config.output.strict && cli::cache::cachedJsonHasReorderSavings(*hit))
                    return 1;
                return 0;
            }
        }

        // Run the full pipeline — dispatch on variant.
        core::AnalysisResult result;
        std::vector<std::filesystem::path> inclusions;
        if (config.variant == core::Variant::Libclang)
        {
#ifdef STRUCT_ALIGN_HAS_LIBCLANG
            core::parser::libclang::ParseFileOptions opts;
            if (config.libclang.compile_commands.has_value())
                opts.compile_commands_path = *config.libclang.compile_commands;
            opts.timeout_seconds = config.libclang.timeout_seconds;
            if (cache_eligible)
                opts.out_inclusions = &inclusions;
            result = core::parser::libclang::parseFile(*input_file, config, opts);
#else
            // Built without Variant B — fall back with a clear diagnostic.
            result = core::parser::analyzeSource(source, *input_file, config);
            core::Diagnostic d;
            d.code = std::string(core::diag::LIBCLANG_NOT_FOUND);
            d.severity = core::Severity::Error;
            d.message = "variant=libclang requested but this build of "
                        "struct-align-cli was compiled with "
                        "BUILD_LIBCLANG_PARSER=OFF";
            d.location.file = *input_file;
            result.errors.push_back(std::move(d));
#endif
        }
        else
        {
            result = core::parser::analyzeSource(source, *input_file, config);
        }

        // Merge any pre-pipeline diagnostics (CLI parse warnings, config load
        // diagnostics).
        for (auto& w : pre_diags.warnings)
            result.warnings.push_back(std::move(w));
        for (auto& e : pre_diags.errors)
            result.errors.push_back(std::move(e));

        // Store cache only on a successful parse so we never cache a partial
        // or error result. errors.empty() is the success predicate (ADR-0007).
        if (cache_eligible && result.errors.empty() && cache_dir_resolved.has_value() &&
            cache_key.has_value())
        {
            const std::string json_out = core::toJson(result);
            cli::cache::storeJson(*cache_dir_resolved, *cache_key, json_out, inclusions);
            std::cout << json_out << '\n';
            return 0;
        }

        return emit(result, config.output);
    }
    catch (const std::bad_alloc&)
    {
        std::cerr << R"({"errors":[{"code":"INTERNAL_ERROR","severity":"error",)"
                     R"("message":"Out of memory","location":{"file":"","line":0,"column":0}}]})"
                  << '\n';
        return 1;
    }
    catch (const std::logic_error& e)
    {
        std::cerr << "internal error (logic): " << e.what() << '\n';
        return 1;
    }
    catch (const std::exception& e)
    {
        std::cerr << "internal error: " << e.what() << '\n';
        return 1;
    }
    catch (...)
    {
        std::cerr << "unknown internal error\n";
        return 1;
    }
}
