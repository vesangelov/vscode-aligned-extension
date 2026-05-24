#include "core/config.hpp"

#include "cli/parse_cache.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <random>
#include <string>
#include <thread>

namespace fs = std::filesystem;

namespace
{

void unsetEnv(const char* name)
{
#if defined(_WIN32)
    _putenv((std::string(name) + "=").c_str());
#else
    ::unsetenv(name);
#endif
}

void setEnv(const char* name, const char* value)
{
#if defined(_WIN32)
    _putenv((std::string(name) + "=" + value).c_str());
#else
    ::setenv(name, value, 1);
#endif
}

// Unique per-test directory under the system temp dir. Avoids cross-test
// pollution and keeps the user's real cache untouched.
class CacheFixture : public ::testing::Test
{
protected:
    void SetUp() override
    {
        std::random_device rd;
        std::mt19937_64 rng(rd());
        const auto tag = std::to_string(rng()) + "-" + std::to_string(rng());
        root_ = fs::temp_directory_path() / ("struct-align-cache-test-" + tag);
        fs::create_directories(root_);
        unsetEnv("STRUCT_ALIGN_CACHE_DIR");
        unsetEnv("XDG_CACHE_HOME");
    }

    void TearDown() override
    {
        std::error_code ec;
        fs::remove_all(root_, ec);
    }

    // Writes `content` to `path` with the given mtime (default: now).
    fs::path writeFile(const fs::path& path, const std::string& content)
    {
        fs::create_directories(path.parent_path());
        std::ofstream f(path);
        f << content;
        return path;
    }

    // Advance a file's mtime forward so cache invalidation triggers without
    // needing the test to sleep. Adds 5 seconds (well beyond any clock skew).
    void bumpMtime(const fs::path& path)
    {
        const auto now = fs::file_time_type::clock::now();
        fs::last_write_time(path, now + std::chrono::seconds(5));
    }

    cli::cache::CacheKey makeKey(const fs::path& input, const std::string& salt = "test-salt-v1")
    {
        cli::cache::CacheKey k;
        k.input = input;
        k.config_hash = "cfg-A";
        k.version_salt = salt;
        return k;
    }

    fs::path root_;
};

} // namespace

TEST_F(CacheFixture, LookupMissOnEmptyDir)
{
    const auto src = writeFile(root_ / "src.hpp", "struct S{ int a; };\n");
    const auto cache = root_ / "cache";
    fs::create_directories(cache);
    EXPECT_FALSE(cli::cache::lookupJson(cache, makeKey(src)).has_value());
}

TEST_F(CacheFixture, StoreThenLookupHit)
{
    const auto src = writeFile(root_ / "src.hpp", "struct S{ int a; };\n");
    const auto cache = root_ / "cache";
    const std::string payload = R"({"hello":"world"})";

    cli::cache::storeJson(cache, makeKey(src), payload, /*deps=*/{});

    auto hit = cli::cache::lookupJson(cache, makeKey(src));
    ASSERT_TRUE(hit.has_value());
    EXPECT_EQ(*hit, payload);
}

TEST_F(CacheFixture, SaltMismatchIsMiss)
{
    const auto src = writeFile(root_ / "src.hpp", "struct S{};\n");
    const auto cache = root_ / "cache";

    cli::cache::storeJson(cache, makeKey(src, "salt-old"), "{}", {});
    // Same key but newer salt — must miss (e.g. struct-align version bumped).
    EXPECT_FALSE(cli::cache::lookupJson(cache, makeKey(src, "salt-new")).has_value());
}

TEST_F(CacheFixture, ConfigHashMismatchIsMiss)
{
    const auto src = writeFile(root_ / "src.hpp", "struct S{};\n");
    const auto cache = root_ / "cache";

    auto key1 = makeKey(src);
    key1.config_hash = "cfg-A";
    cli::cache::storeJson(cache, key1, "{}", {});

    auto key2 = key1;
    key2.config_hash = "cfg-B";
    EXPECT_FALSE(cli::cache::lookupJson(cache, key2).has_value());
}

TEST_F(CacheFixture, InputMtimeBumpInvalidates)
{
    const auto src = writeFile(root_ / "src.hpp", "struct S{};\n");
    const auto cache = root_ / "cache";

    cli::cache::storeJson(cache, makeKey(src), R"({"v":1})", {});
    ASSERT_TRUE(cli::cache::lookupJson(cache, makeKey(src)).has_value());

    // User edits the input — mtime jumps past built_at_ns.
    bumpMtime(src);
    EXPECT_FALSE(cli::cache::lookupJson(cache, makeKey(src)).has_value());
}

TEST_F(CacheFixture, DepMtimeBumpInvalidates)
{
    const auto src = writeFile(root_ / "src.hpp", "#include \"dep.hpp\"\n");
    const auto dep = writeFile(root_ / "dep.hpp", "struct D{ int x; };\n");
    const auto cache = root_ / "cache";

    cli::cache::storeJson(cache, makeKey(src), R"({"v":1})", { dep });
    ASSERT_TRUE(cli::cache::lookupJson(cache, makeKey(src)).has_value());

    // User edits a transitively-included header — cache must invalidate even
    // though the input file itself is untouched. This is the whole point of
    // dependency tracking (ADR-0004 §"Phase 4.5").
    bumpMtime(dep);
    EXPECT_FALSE(cli::cache::lookupJson(cache, makeKey(src)).has_value());
}

TEST_F(CacheFixture, MissingDepInvalidates)
{
    const auto src = writeFile(root_ / "src.hpp", "#include \"dep.hpp\"\n");
    const auto dep = writeFile(root_ / "dep.hpp", "struct D{};\n");
    const auto cache = root_ / "cache";

    cli::cache::storeJson(cache, makeKey(src), R"({"v":1})", { dep });
    ASSERT_TRUE(cli::cache::lookupJson(cache, makeKey(src)).has_value());

    // Header was deleted — cache must miss (would be a real bug to serve a
    // stale result that referenced types from the now-gone header).
    fs::remove(dep);
    EXPECT_FALSE(cli::cache::lookupJson(cache, makeKey(src)).has_value());
}

TEST_F(CacheFixture, CompileCommandsMtimeBumpInvalidates)
{
    const auto src = writeFile(root_ / "src.hpp", "struct S{};\n");
    const auto cc = writeFile(root_ / "compile_commands.json", "[]");
    const auto cache = root_ / "cache";

    auto key = makeKey(src);
    key.compile_commands = cc;

    cli::cache::storeJson(cache, key, R"({"v":1})", {});
    ASSERT_TRUE(cli::cache::lookupJson(cache, key).has_value());

    bumpMtime(cc);
    EXPECT_FALSE(cli::cache::lookupJson(cache, key).has_value());
}

TEST_F(CacheFixture, CorruptedEntryIsMissNotCrash)
{
    const auto src = writeFile(root_ / "src.hpp", "struct S{};\n");
    const auto cache = root_ / "cache";
    fs::create_directories(cache);

    // Force a corrupt entry into the cache at the same hash. lookupJson must
    // treat it as MISS and not throw.
    const std::string hash = cli::cache::makeKeyHash(makeKey(src));
    std::ofstream(cache / (hash + ".json")) << "{ not valid json";

    EXPECT_FALSE(cli::cache::lookupJson(cache, makeKey(src)).has_value());
}

TEST_F(CacheFixture, ResolveCacheDirHonorsExplicit)
{
    const auto explicit_dir = root_ / "my-cache";
    const auto resolved = cli::cache::resolveCacheDir(explicit_dir);
    EXPECT_EQ(resolved, explicit_dir);
    EXPECT_TRUE(fs::exists(resolved));
}

TEST_F(CacheFixture, ResolveCacheDirHonorsEnvVar)
{
    const auto env_dir = root_ / "env-cache";
    setEnv("STRUCT_ALIGN_CACHE_DIR", env_dir.string().c_str());
    const auto resolved = cli::cache::resolveCacheDir();
    EXPECT_EQ(resolved, env_dir);
    EXPECT_TRUE(fs::exists(resolved));
    unsetEnv("STRUCT_ALIGN_CACHE_DIR");
}

TEST_F(CacheFixture, KeyHashIsDeterministic)
{
    const auto src = writeFile(root_ / "src.hpp", "x");
    EXPECT_EQ(cli::cache::makeKeyHash(makeKey(src)), cli::cache::makeKeyHash(makeKey(src)));
}

TEST_F(CacheFixture, KeyHashChangesWithSalt)
{
    const auto src = writeFile(root_ / "src.hpp", "x");
    EXPECT_NE(cli::cache::makeKeyHash(makeKey(src, "salt-1")),
              cli::cache::makeKeyHash(makeKey(src, "salt-2")));
}

TEST_F(CacheFixture, HashConfigStableForSameInputs)
{
    core::Config a;
    a.platform = TargetPlatform::X86_64_LINUX;
    a.variant = core::Variant::Libclang;
    a.stdlib_impl = core::StdlibImpl::Libstdcxx;
    a.output.padding_percentage_threshold = 5.0;

    core::Config b = a;
    EXPECT_EQ(cli::cache::hashConfig(a), cli::cache::hashConfig(b));
}

TEST_F(CacheFixture, HashConfigSensitiveToPlatform)
{
    core::Config a;
    a.platform = TargetPlatform::X86_64_LINUX;
    core::Config b = a;
    b.platform = TargetPlatform::X86_64_WINDOWS;
    EXPECT_NE(cli::cache::hashConfig(a), cli::cache::hashConfig(b));
}

TEST_F(CacheFixture, HashConfigIgnoresLoggingAndFormat)
{
    // Logging level and output format don't change analysis output, so
    // toggling them must not invalidate cache entries — otherwise every
    // `--text` vs `--json` invocation would be a cache miss.
    core::Config a;
    core::Config b = a;
    b.logging.level = core::log::Level::Debug;
    b.output.format = core::OutputFormat::Json;
    EXPECT_EQ(cli::cache::hashConfig(a), cli::cache::hashConfig(b));
}

TEST_F(CacheFixture, HashConfigSensitiveToCustomTypes)
{
    core::Config a;
    core::Config b = a;
    b.types["MyType"] = core::ConfigTypeEntry{ 16, 8 };
    EXPECT_NE(cli::cache::hashConfig(a), cli::cache::hashConfig(b));
}

// ─── cachedJsonHasReorderSavings ─────────────────────────────────────────────
// Used by the CLI's --strict path on a cache hit to decide exit code without
// re-running libclang.

TEST_F(CacheFixture, CachedJsonReorderSavingsTrueWhenAnyStructHasSavings)
{
    const std::string json =
        R"({"structs":[{"name":"A","bytes_saved":0},{"name":"B","bytes_saved":8}]})";
    EXPECT_TRUE(cli::cache::cachedJsonHasReorderSavings(json));
}

TEST_F(CacheFixture, CachedJsonReorderSavingsFalseWhenAllZero)
{
    const std::string json =
        R"({"structs":[{"name":"A","bytes_saved":0},{"name":"B","bytes_saved":0}]})";
    EXPECT_FALSE(cli::cache::cachedJsonHasReorderSavings(json));
}

TEST_F(CacheFixture, CachedJsonReorderSavingsFalseWhenBytesSavedIsNull)
{
    // `bytes_saved` is null for already-optimal or unoptimizable structs.
    const std::string json = R"({"structs":[{"name":"A","bytes_saved":null}]})";
    EXPECT_FALSE(cli::cache::cachedJsonHasReorderSavings(json));
}

TEST_F(CacheFixture, CachedJsonReorderSavingsFalseOnEmptyStructs)
{
    EXPECT_FALSE(cli::cache::cachedJsonHasReorderSavings(R"({"structs":[]})"));
}

TEST_F(CacheFixture, CachedJsonReorderSavingsFalseOnCorruptInput)
{
    // Malformed JSON must not throw — treat as "no savings" so the gate
    // doesn't fail on broken cache. Cache layer separately invalidates
    // corrupt entries via the schema check in lookupJson.
    EXPECT_FALSE(cli::cache::cachedJsonHasReorderSavings("{not json"));
    EXPECT_FALSE(cli::cache::cachedJsonHasReorderSavings(""));
    EXPECT_FALSE(cli::cache::cachedJsonHasReorderSavings("null"));
}
