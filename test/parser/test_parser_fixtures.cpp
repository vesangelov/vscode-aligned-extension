#include "core/analysis_result.hpp"
#include "core/config.hpp"
#include "core/reporter.hpp"
#include "core/types.hpp"

#include "parser/pipeline.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <sstream>
#include <string>
#include <vector>

// End-to-end fixture runner — ADR-0010 §"Test fixture format".
//
// Discovers each subdirectory under STRUCT_ALIGN_FIXTURES_DIR. For each
// directory `<name>`, reads `input.hpp`, runs the full pipeline (with the
// fixture's optional `config.json` override or defaults), serializes to JSON,
// and compares with `expected.<platform>.json` or `expected.json`.
//
// Non-deterministic fields (input.file, analyzed_at, generator.version) are
// normalized on both sides before comparison.

namespace fs = std::filesystem;

#ifndef STRUCT_ALIGN_FIXTURES_DIR
#define STRUCT_ALIGN_FIXTURES_DIR "."
#endif

namespace
{

std::string readFile(const fs::path& p)
{
    std::ifstream f(p);
    if (!f.is_open())
        return {};
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void normalize(nlohmann::json& j, const std::string& fixture_name)
{
    // input.file → "<fixture>/input.hpp" relative form
    if (j.contains("input") && j["input"].is_object())
    {
        if (j["input"].contains("file"))
            j["input"]["file"] = fixture_name + "/input.hpp";
        if (j["input"].contains("analyzed_at"))
            j["input"]["analyzed_at"] = "<<NORMALIZED>>";
    }
    // generator.version is the project version — not part of fixture identity.
    if (j.contains("generator") && j["generator"].is_object() && j["generator"].contains("version"))
    {
        j["generator"]["version"] = "<<NORMALIZED>>";
    }
    // Normalize source_location.file paths to use the fixture-relative form.
    auto normalize_file_field = [&](nlohmann::json& node)
    {
        if (node.is_object() && node.contains("file"))
            node["file"] = fixture_name + "/input.hpp";
    };
    if (j.contains("structs") && j["structs"].is_array())
    {
        for (auto& s : j["structs"])
        {
            if (s.contains("source_location"))
                normalize_file_field(s["source_location"]);
        }
    }
    for (const char* bag : { "warnings", "errors" })
    {
        if (!j.contains(bag) || !j[bag].is_array())
            continue;
        for (auto& d : j[bag])
        {
            if (d.contains("location"))
                normalize_file_field(d["location"]);
        }
    }
}

// Discover fixtures at test discovery time. Each subdir of the fixtures root
// becomes one test instance.
std::vector<std::string> discoverFixtures()
{
    std::vector<std::string> names;
    fs::path root(STRUCT_ALIGN_FIXTURES_DIR);
    if (!fs::exists(root) || !fs::is_directory(root))
        return names;
    for (const auto& entry : fs::directory_iterator(root))
    {
        if (!entry.is_directory())
            continue;
        const auto name = entry.path().filename().string();
        if (!fs::exists(entry.path() / "input.hpp"))
            continue;
        names.push_back(name);
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::string platformName(TargetPlatform p)
{
    switch (p)
    {
    case TargetPlatform::X86_64_LINUX:
        return "linux";
    case TargetPlatform::X86_64_WINDOWS:
        return "windows";
    case TargetPlatform::X86_32:
        return "x86_32";
    }
    return "linux";
}

} // namespace

class ParserFixtureTest : public ::testing::TestWithParam<std::string>
{
};

TEST_P(ParserFixtureTest, MatchesExpected)
{
    const std::string fixture_name = GetParam();
    const fs::path fixture_dir = fs::path(STRUCT_ALIGN_FIXTURES_DIR) / fixture_name;

    const std::string source = readFile(fixture_dir / "input.hpp");
    ASSERT_FALSE(source.empty()) << "Empty or missing input.hpp for " << fixture_name;

    // Per-fixture default platform: try expected.<platform>.json in order.
    // For now, run only on x86_64-linux and pick the matching expected file.
    core::Config cfg;
    cfg.platform = TargetPlatform::X86_64_LINUX;
    cfg.stdlib_impl = core::StdlibImpl::Libstdcxx;
    cfg.variant = core::Variant::Lightweight;
    cfg.output.format = core::OutputFormat::Json;

    auto result = core::parser::analyzeSource(source, (fixture_name + "/input.hpp"), cfg);
    const std::string actual_str = core::toJson(result);

    // Determine expected file path: prefer platform-specific.
    fs::path expected_path = fixture_dir / ("expected." + platformName(cfg.platform) + ".json");
    if (!fs::exists(expected_path))
        expected_path = fixture_dir / "expected.json";
    ASSERT_TRUE(fs::exists(expected_path)) << "Missing expected JSON for fixture " << fixture_name;

    const std::string expected_str = readFile(expected_path);

    nlohmann::json expected;
    nlohmann::json actual;
    try
    {
        expected = nlohmann::json::parse(expected_str);
        actual = nlohmann::json::parse(actual_str);
    }
    catch (const std::exception& e)
    {
        FAIL() << "JSON parse error in fixture " << fixture_name << ": " << e.what();
    }

    normalize(expected, fixture_name);
    normalize(actual, fixture_name);

    if (expected != actual)
    {
        FAIL() << "Fixture mismatch for " << fixture_name << "\n"
               << "--- EXPECTED ---\n"
               << expected.dump(2) << "\n"
               << "--- ACTUAL ---\n"
               << actual.dump(2) << "\n";
    }
}

INSTANTIATE_TEST_SUITE_P(AllFixtures,
                         ParserFixtureTest,
                         ::testing::ValuesIn(discoverFixtures()),
                         [](const auto& info) -> std::string
                         {
                             // Sanitize fixture name for test ID (only [A-Za-z0-9_]).
                             std::string s = info.param;
                             for (char& c : s)
                                 if (!std::isalnum(static_cast<unsigned char>(c)))
                                     c = '_';
                             return s;
                         });
