#include "cli/parse_cache.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace cli::cache
{

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace
{

constexpr int kSchemaVersion = 1;
constexpr const char* kCacheSubdir = "struct-align";

// ─── FNV-1a 64-bit ────────────────────────────────────────────────────────────
// Used for cache keys. Deterministic across runs (unlike std::hash). Cheap.
std::string fnv1a64Hex(std::string_view data)
{
    std::uint64_t h = 0xcbf29ce484222325ULL;
    for (unsigned char c : data)
    {
        h ^= c;
        h *= 0x100000001b3ULL;
    }
    std::ostringstream oss;
    oss << std::hex << std::setw(16) << std::setfill('0') << h;
    return oss.str();
}

// ─── mtime helper ─────────────────────────────────────────────────────────────
// Returns file mtime as nanoseconds since epoch, or -1 if the file is missing
// / unreadable. Using int64_t so "missing" sorts before any real timestamp.
std::int64_t mtimeNs(const fs::path& p)
{
    std::error_code ec;
    if (!fs::exists(p, ec))
        return -1;
    const auto ftime = fs::last_write_time(p, ec);
    if (ec)
        return -1;
    const auto sys = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        ftime - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
    return std::chrono::duration_cast<std::chrono::nanoseconds>(sys.time_since_epoch()).count();
}

std::int64_t nowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// ─── Platform-default cache dir ──────────────────────────────────────────────
fs::path platformDefaultCacheDir()
{
#if defined(_WIN32)
    if (const char* lad = std::getenv("LOCALAPPDATA"); lad != nullptr && lad[0] != '\0')
        return fs::path(lad) / kCacheSubdir / "Cache";
    // Last-resort fallback — tmp dir, so we never crash on a stripped env.
    return fs::temp_directory_path() / kCacheSubdir;
#else
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg != nullptr && xdg[0] != '\0')
        return fs::path(xdg) / kCacheSubdir;
    if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0')
        return fs::path(home) / ".cache" / kCacheSubdir;
    return fs::temp_directory_path() / kCacheSubdir;
#endif
}

} // namespace

fs::path resolveCacheDir(const fs::path& explicit_dir)
{
    fs::path dir;
    if (!explicit_dir.empty())
        dir = explicit_dir;
    else if (const char* env = std::getenv("STRUCT_ALIGN_CACHE_DIR");
             env != nullptr && env[0] != '\0')
        dir = fs::path(env);
    else
        dir = platformDefaultCacheDir();

    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

std::string makeKeyHash(const CacheKey& key)
{
    // Order matters for determinism. Concatenate fields with a separator that
    // can't appear in any field (NUL byte).
    std::string buf;
    buf.reserve(256);
    std::error_code ec;
    const std::string canon_input = fs::weakly_canonical(key.input, ec).string();
    const std::string canon_cc = key.compile_commands.empty()
                                     ? std::string{}
                                     : fs::weakly_canonical(key.compile_commands, ec).string();
    buf.append(canon_input);
    buf.push_back('\0');
    buf.append(canon_cc);
    buf.push_back('\0');
    buf.append(key.config_hash);
    buf.push_back('\0');
    buf.append(key.version_salt);
    return fnv1a64Hex(buf);
}

std::string hashConfig(const core::Config& cfg)
{
    // Only include fields that affect AnalysisResult. Logging, output format,
    // libclang path/timeout are deliberately excluded.
    std::ostringstream oss;
    oss << static_cast<int>(cfg.platform) << '|' << static_cast<int>(cfg.variant) << '|'
        << static_cast<int>(cfg.stdlib_impl) << '|' << cfg.output.padding_percentage_threshold;
    oss << "|types=";
    for (const auto& [name, entry] : cfg.types)
    {
        // std::map iterates in sorted key order — deterministic.
        oss << name << ':' << entry.size << ',' << entry.align << ';';
    }
    return fnv1a64Hex(oss.str());
}

std::optional<core::AnalysisResult> lookup(const fs::path& /*cache_dir*/, const CacheKey& /*key*/)
{
    // Reserved for a future fromJson-based round-trip API. Today we cache the
    // emitted JSON string directly (lookupJson / storeJson below) because
    // AnalysisResult has no deserializer and the CLI's job is to emit JSON.
    return std::nullopt;
}

void store(const fs::path& /*cache_dir*/,
           const CacheKey& /*key*/,
           const core::AnalysisResult& /*result*/,
           const std::vector<fs::path>& /*dependencies*/)
{
    // See `lookup` note. Use storeJson instead.
}

// ─── JSON-string cache (the one main.cpp actually uses) ──────────────────────

std::optional<std::string> lookupJson(const fs::path& cache_dir, const CacheKey& key)
{
    const fs::path entry_path = cache_dir / (makeKeyHash(key) + ".json");
    std::error_code ec;
    if (!fs::exists(entry_path, ec))
        return std::nullopt;

    std::ifstream f(entry_path);
    if (!f.is_open())
        return std::nullopt;

    json j;
    try
    {
        f >> j;
    }
    catch (const json::exception&)
    {
        return std::nullopt;
    }

    if (!j.is_object() || j.value("schema_version", 0) != kSchemaVersion)
        return std::nullopt;
    if (j.value("salt", std::string{}) != key.version_salt)
        return std::nullopt;
    if (j.value("config_hash", std::string{}) != key.config_hash)
        return std::nullopt;

    const std::int64_t built_at = j.value("built_at_ns", std::int64_t{ -1 });
    if (built_at < 0)
        return std::nullopt;

    // Input file must not be newer than the cache entry.
    const std::int64_t input_mtime = mtimeNs(key.input);
    if (input_mtime < 0 || input_mtime > built_at)
        return std::nullopt;

    // compile_commands.json (if used) must not be newer.
    if (!key.compile_commands.empty())
    {
        const std::int64_t cc_mtime = mtimeNs(key.compile_commands);
        if (cc_mtime < 0 || cc_mtime > built_at)
            return std::nullopt;
    }

    // Every dep must exist AND be no newer than built_at. Listed mtime is
    // ignored — we trust filesystem state, not the stored snapshot.
    if (j.contains("deps") && j["deps"].is_array())
    {
        for (const auto& dep : j["deps"])
        {
            const std::string path_s = dep.value("path", std::string{});
            if (path_s.empty())
                return std::nullopt;
            const std::int64_t dep_mtime = mtimeNs(path_s);
            if (dep_mtime < 0 || dep_mtime > built_at)
                return std::nullopt;
        }
    }

    if (!j.contains("analysis_json") || !j["analysis_json"].is_string())
        return std::nullopt;
    return j["analysis_json"].get<std::string>();
}

void storeJson(const fs::path& cache_dir,
               const CacheKey& key,
               const std::string& analysis_json,
               const std::vector<fs::path>& dependencies)
{
    std::error_code ec;
    fs::create_directories(cache_dir, ec);
    if (ec)
        return;

    json j = {
        { "schema_version", kSchemaVersion },
        { "salt", key.version_salt },
        { "config_hash", key.config_hash },
        { "built_at_ns", nowNs() },
        { "input_path", fs::weakly_canonical(key.input, ec).string() },
        { "analysis_json", analysis_json },
    };
    json deps = json::array();
    for (const auto& d : dependencies)
    {
        deps.push_back({ { "path", d.string() }, { "mtime_ns", mtimeNs(d) } });
    }
    j["deps"] = std::move(deps);

    // Atomic write: temp file + rename. Random suffix avoids collisions when
    // two CLI invocations race on the same cache entry.
    static thread_local std::mt19937_64 rng{ std::random_device{}() };
    const auto rand_hex = [&]()
    {
        std::ostringstream oss;
        oss << std::hex << std::setw(16) << std::setfill('0') << rng();
        return oss.str();
    };
    const fs::path final_path = cache_dir / (makeKeyHash(key) + ".json");
    const fs::path temp_path = cache_dir / (makeKeyHash(key) + ".tmp." + rand_hex());

    {
        std::ofstream f(temp_path);
        if (!f.is_open())
            return;
        f << j.dump();
        if (!f.good())
        {
            fs::remove(temp_path, ec);
            return;
        }
    }
    fs::rename(temp_path, final_path, ec);
    if (ec)
        fs::remove(temp_path, ec);
}

bool cachedJsonHasReorderSavings(const std::string& analysis_json)
{
    json j;
    try
    {
        j = json::parse(analysis_json);
    }
    catch (const json::exception&)
    {
        return false;
    }
    if (!j.is_object() || !j.contains("structs") || !j["structs"].is_array())
        return false;
    const auto& structs = j["structs"];
    return std::any_of(structs.begin(),
                       structs.end(),
                       [](const json& s)
                       {
                           if (!s.is_object() || !s.contains("bytes_saved"))
                               return false;
                           const auto& bs = s["bytes_saved"];
                           return bs.is_number_integer() && bs.get<std::int64_t>() > 0;
                       });
}

} // namespace cli::cache
