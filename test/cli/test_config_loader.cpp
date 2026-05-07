#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

#include <gtest/gtest.h>

#include "cli/config_loader.hpp"

namespace fs = std::filesystem;

namespace
{

// Portable env-var helpers — POSIX vs Windows.
void unsetEnvVar(const char* name)
{
#if defined(_WIN32)
    _putenv((std::string(name) + "=").c_str());
#else
    ::unsetenv(name);
#endif
}

void setEnvVar(const char* name, const char* value)
{
#if defined(_WIN32)
    _putenv((std::string(name) + "=" + value).c_str());
#else
    ::setenv(name, value, 1);
#endif
}

cli::HostInfo testHost()
{
    return {TargetPlatform::X86_64_LINUX, core::StdlibImpl::Libstdcxx};
}

class ConfigLoaderTest : public ::testing::Test
{
protected:
    fs::path temp_dir;

    void SetUp() override
    {
        std::random_device rd;
        const std::string suffix =
            std::to_string(rd()) + "-" +
            ::testing::UnitTest::GetInstance()->current_test_info()->name();
        temp_dir = fs::temp_directory_path() / ("struct-align-test-" + suffix);
        fs::create_directories(temp_dir);

        // Clear any inherited env so tests are deterministic.
        for (const char* var : {
            "STRUCT_ALIGN_PLATFORM", "STRUCT_ALIGN_VARIANT",
            "STRUCT_ALIGN_STDLIB_IMPL", "STRUCT_ALIGN_LIBCLANG__PATH",
            "STRUCT_ALIGN_LIBCLANG__COMPILE_COMMANDS",
            "STRUCT_ALIGN_LOGGING__LEVEL"
        })
        {
            unsetEnvVar(var);
        }
    }

    void TearDown() override
    {
        std::error_code ec;
        fs::remove_all(temp_dir, ec);
    }

    fs::path writeFile(const std::string& name, const std::string& content)
    {
        fs::path p = temp_dir / name;
        std::ofstream f(p);
        f << content;
        return p;
    }

    cli::ConfigSources sourcesSkippingFiles()
    {
        cli::ConfigSources s;
        s.skip_config_files = true;
        return s;
    }
};

} // namespace

// ─── Layer 5 — defaults ──────────────────────────────────────────────────────

TEST_F(ConfigLoaderTest, Defaults_ApplyHostInfo)
{
    core::AnalysisResult d;
    auto cfg = cli::loadConfig(sourcesSkippingFiles(), testHost(), d);
    EXPECT_EQ(cfg.platform, TargetPlatform::X86_64_LINUX);
    EXPECT_EQ(cfg.stdlib_impl, core::StdlibImpl::Libstdcxx);
    EXPECT_EQ(cfg.variant, core::Variant::Lightweight);
    EXPECT_EQ(cfg.output.format, core::OutputFormat::Text);
    EXPECT_DOUBLE_EQ(cfg.output.padding_percentage_threshold, 5.0);
    EXPECT_TRUE(d.errors.empty());
    EXPECT_TRUE(d.warnings.empty());
}

// ─── Layer 1 — CLI overrides ─────────────────────────────────────────────────

TEST_F(ConfigLoaderTest, CliOverrides_ChangeFields)
{
    cli::ConfigSources s = sourcesSkippingFiles();
    s.cli_overrides["platform"]                              = "x86_64-windows";
    s.cli_overrides["variant"]                               = "libclang";
    s.cli_overrides["output.format"]                         = "json";
    s.cli_overrides["output.padding_percentage_threshold"]   = "10.5";
    s.cli_overrides["logging.level"]                         = "debug";

    core::AnalysisResult d;
    auto cfg = cli::loadConfig(s, testHost(), d);
    EXPECT_EQ(cfg.platform, TargetPlatform::X86_64_WINDOWS);
    EXPECT_EQ(cfg.variant, core::Variant::Libclang);
    EXPECT_EQ(cfg.output.format, core::OutputFormat::Json);
    EXPECT_DOUBLE_EQ(cfg.output.padding_percentage_threshold, 10.5);
    EXPECT_EQ(cfg.logging.level, core::log::Level::Debug);
    EXPECT_TRUE(d.errors.empty());
}

TEST_F(ConfigLoaderTest, CliOverrides_InvalidValueEmitsWarning)
{
    cli::ConfigSources s = sourcesSkippingFiles();
    s.cli_overrides["platform"] = "not-a-platform";

    core::AnalysisResult d;
    auto cfg = cli::loadConfig(s, testHost(), d);
    EXPECT_EQ(cfg.platform, TargetPlatform::X86_64_LINUX); // unchanged
    ASSERT_EQ(d.warnings.size(), 1u);
    EXPECT_EQ(d.warnings[0].code, "INTERNAL_ERROR");
}

TEST_F(ConfigLoaderTest, CliTypes_AddedToRegistry)
{
    cli::ConfigSources s = sourcesSkippingFiles();
    s.cli_types["MyType"]    = {16, 8};
    s.cli_types["AnotherT"]  = {24, 8};

    core::AnalysisResult d;
    auto cfg = cli::loadConfig(s, testHost(), d);
    ASSERT_EQ(cfg.types.size(), 2u);
    EXPECT_EQ(cfg.types["MyType"].size, 16u);
    EXPECT_EQ(cfg.types["MyType"].align, 8u);
    EXPECT_EQ(cfg.types["AnotherT"].size, 24u);
}

// ─── Layer 2 — env vars ──────────────────────────────────────────────────────

TEST_F(ConfigLoaderTest, EnvVars_ChangeFields)
{
    setEnvVar("STRUCT_ALIGN_PLATFORM",            "x86_32");
    setEnvVar("STRUCT_ALIGN_VARIANT",             "libclang");
    setEnvVar("STRUCT_ALIGN_LIBCLANG__PATH",      "/opt/llvm/lib/libclang.so");
    setEnvVar("STRUCT_ALIGN_LOGGING__LEVEL",      "warn");

    core::AnalysisResult d;
    auto cfg = cli::loadConfig(sourcesSkippingFiles(), testHost(), d);
    EXPECT_EQ(cfg.platform, TargetPlatform::X86_32);
    EXPECT_EQ(cfg.variant, core::Variant::Libclang);
    ASSERT_TRUE(cfg.libclang.path.has_value());
    EXPECT_EQ(*cfg.libclang.path, "/opt/llvm/lib/libclang.so");
    EXPECT_EQ(cfg.logging.level, core::log::Level::Warn);
}

TEST_F(ConfigLoaderTest, EnvVars_InvalidValueEmitsWarning)
{
    setEnvVar("STRUCT_ALIGN_PLATFORM", "bogus");

    core::AnalysisResult d;
    auto cfg = cli::loadConfig(sourcesSkippingFiles(), testHost(), d);
    EXPECT_EQ(cfg.platform, TargetPlatform::X86_64_LINUX); // host default
    ASSERT_FALSE(d.warnings.empty());
}

// ─── Precedence ──────────────────────────────────────────────────────────────

TEST_F(ConfigLoaderTest, CliBeatsEnv)
{
    setEnvVar("STRUCT_ALIGN_PLATFORM", "x86_32");

    cli::ConfigSources s = sourcesSkippingFiles();
    s.cli_overrides["platform"] = "x86_64-windows";

    core::AnalysisResult d;
    auto cfg = cli::loadConfig(s, testHost(), d);
    EXPECT_EQ(cfg.platform, TargetPlatform::X86_64_WINDOWS);
}

// ─── Layer 3 — project config file ───────────────────────────────────────────

TEST_F(ConfigLoaderTest, ProjectConfigFile_Loads)
{
    auto path = writeFile("struct-align.config.json", R"({
        "schema_version": "1.0.0",
        "platform": "x86_64-windows",
        "variant": "libclang",
        "types": {
            "MyOpaque": {"size": 24, "align": 8}
        }
    })");

    cli::ConfigSources s;
    s.explicit_config_path = path.string();

    core::AnalysisResult d;
    auto cfg = cli::loadConfig(s, testHost(), d);
    EXPECT_EQ(cfg.platform, TargetPlatform::X86_64_WINDOWS);
    EXPECT_EQ(cfg.variant, core::Variant::Libclang);
    ASSERT_EQ(cfg.types.count("MyOpaque"), 1u);
    EXPECT_EQ(cfg.types["MyOpaque"].size, 24u);
    EXPECT_TRUE(d.errors.empty());
}

TEST_F(ConfigLoaderTest, ProjectConfigFile_MalformedJson_EmitsError)
{
    auto path = writeFile("struct-align.config.json", "{ this is not valid json");

    cli::ConfigSources s;
    s.explicit_config_path = path.string();

    core::AnalysisResult d;
    cli::loadConfig(s, testHost(), d);
    ASSERT_FALSE(d.errors.empty());
    EXPECT_EQ(d.errors[0].code, "IO_ERROR");
}

TEST_F(ConfigLoaderTest, ProjectConfigFile_MajorVersionMismatch_EmitsError)
{
    auto path = writeFile("struct-align.config.json", R"({
        "schema_version": "2.0.0",
        "platform": "x86_32"
    })");

    cli::ConfigSources s;
    s.explicit_config_path = path.string();

    core::AnalysisResult d;
    auto cfg = cli::loadConfig(s, testHost(), d);
    EXPECT_EQ(cfg.platform, TargetPlatform::X86_64_LINUX); // file rejected
    ASSERT_FALSE(d.errors.empty());
    EXPECT_EQ(d.errors[0].code, "INTERNAL_ERROR");
}

// ─── parseCliArgs ────────────────────────────────────────────────────────────

TEST_F(ConfigLoaderTest, ParseCliArgs_LongFlagWithEquals)
{
    const char* argv[] = {"struct-align", "--platform=x86_32", "input.hpp"};
    int argc = 3;

    std::optional<std::string> input_file;
    core::AnalysisResult d;
    auto s = cli::parseCliArgs(argc, const_cast<char**>(argv), input_file, d);

    EXPECT_EQ(s.cli_overrides.at("platform"), "x86_32");
    ASSERT_TRUE(input_file.has_value());
    EXPECT_EQ(*input_file, "input.hpp");
    EXPECT_FALSE(s.skip_config_files);
}

TEST_F(ConfigLoaderTest, ParseCliArgs_LongFlagSpaceSeparated)
{
    const char* argv[] = {"struct-align", "--platform", "x86_64-windows"};
    int argc = 3;

    std::optional<std::string> input_file;
    core::AnalysisResult d;
    auto s = cli::parseCliArgs(argc, const_cast<char**>(argv), input_file, d);

    EXPECT_EQ(s.cli_overrides.at("platform"), "x86_64-windows");
    EXPECT_FALSE(input_file.has_value());
}

TEST_F(ConfigLoaderTest, ParseCliArgs_BooleanFlags)
{
    const char* argv[] = {"struct-align", "--no-config", "--json"};
    int argc = 3;

    std::optional<std::string> input_file;
    core::AnalysisResult d;
    auto s = cli::parseCliArgs(argc, const_cast<char**>(argv), input_file, d);

    EXPECT_TRUE(s.skip_config_files);
    EXPECT_EQ(s.cli_overrides.at("output.format"), "json");
}

TEST_F(ConfigLoaderTest, ParseCliArgs_TypeFlag)
{
    const char* argv[] = {"struct-align", "--type", "MyType=16,8"};
    int argc = 3;

    std::optional<std::string> input_file;
    core::AnalysisResult d;
    auto s = cli::parseCliArgs(argc, const_cast<char**>(argv), input_file, d);

    ASSERT_EQ(s.cli_types.count("MyType"), 1u);
    EXPECT_EQ(s.cli_types["MyType"].size, 16u);
    EXPECT_EQ(s.cli_types["MyType"].align, 8u);
}

TEST_F(ConfigLoaderTest, ParseCliArgs_MultipleInputsWarnsAndKeepsLast)
{
    const char* argv[] = {"struct-align", "first.hpp", "second.hpp"};
    int argc = 3;

    std::optional<std::string> input_file;
    core::AnalysisResult d;
    cli::parseCliArgs(argc, const_cast<char**>(argv), input_file, d);

    ASSERT_TRUE(input_file.has_value());
    EXPECT_EQ(*input_file, "second.hpp");
    EXPECT_FALSE(d.warnings.empty());
}

// ─── Walk-up discovery ───────────────────────────────────────────────────────

TEST_F(ConfigLoaderTest, WalkUp_FindsConfigInParentDir)
{
    // Set up: temp_dir/struct-align.config.json + temp_dir/sub/input.hpp
    writeFile("struct-align.config.json", R"({"schema_version":"1.0.0","variant":"libclang"})");
    fs::create_directories(temp_dir / "sub");
    fs::path input_path = temp_dir / "sub" / "input.hpp";
    std::ofstream(input_path) << "// dummy\n";

    // Place a .struct-align-root marker so walk-up doesn't escape temp_dir.
    std::ofstream(temp_dir / ".struct-align-root");

    cli::ConfigSources s;
    s.walk_start_dir = (temp_dir / "sub").string();

    core::AnalysisResult d;
    auto cfg = cli::loadConfig(s, testHost(), d);
    EXPECT_EQ(cfg.variant, core::Variant::Libclang);
}

TEST_F(ConfigLoaderTest, NoConfigFlag_SkipsFileLayers)
{
    // File would set platform=x86_32 if loaded.
    auto path = writeFile("struct-align.config.json",
        R"({"schema_version":"1.0.0","platform":"x86_32"})");

    cli::ConfigSources s;
    s.skip_config_files    = true;
    s.explicit_config_path = path.string(); // would normally take precedence

    core::AnalysisResult d;
    auto cfg = cli::loadConfig(s, testHost(), d);
    EXPECT_EQ(cfg.platform, TargetPlatform::X86_64_LINUX); // host default, file skipped
}
