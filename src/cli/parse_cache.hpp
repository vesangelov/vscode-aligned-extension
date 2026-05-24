#pragma once

#include "core/analysis_result.hpp"
#include "core/config.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

// Disk cache for libclang Variant B (ADR-0004 §"Phase 4.5 — Caching").
//
// Why: libclang parses a single .cpp in 100ms–2s. For an extension that re-runs
// on every save, this is the dominant cost. Caching keyed on input mtime,
// compile-commands mtime, AND every transitively included header's mtime
// (captured via clang_getInclusions during the previous parse) eliminates
// re-parses when the user just retouches the editor without semantic change.
//
// Where entries live:
//   * Linux:   $XDG_CACHE_HOME/struct-align/  or  ~/.cache/struct-align/
//   * macOS:   ~/Library/Caches/struct-align/  (or XDG_CACHE_HOME if set)
//   * Windows: %LOCALAPPDATA%\struct-align\Cache\
//
// Override priority:
//   1. ResolveCacheDirArgs::explicit_dir  (e.g. --cache-dir CLI flag)
//   2. STRUCT_ALIGN_CACHE_DIR env var
//   3. Platform default above
//
// Entry filename: <fnv1a-64-of-key>.json (deterministic across runs).
// Entry contents: { schema_version, salt, config_hash, built_at_ns,
//                   deps: [{path, mtime_ns}], result: {ADR-0003 AnalysisResult} }
//
// Invalidation triggers a MISS:
//   * salt mismatch                (struct-align or libclang version bumped)
//   * config_hash mismatch         (platform / stdlib / custom types changed)
//   * input file mtime > built_at  (user edited the .cpp/.hpp)
//   * any dep mtime > built_at     (user edited an included header)
//   * dep file no longer exists    (header was deleted)
//   * compile_commands.json mtime > built_at  (build flags changed)
//
// Concurrency: writes are atomic via temp-file + rename. Two CLI invocations
// racing on the same file may both parse, but only one entry will land —
// the loser is silently replaced. (No locking — adds 50 LOC for ~zero benefit.)

namespace cli::cache
{

struct CacheKey
{
    std::filesystem::path input;            // absolute path to source file
    std::filesystem::path compile_commands; // empty = none (still cacheable)
    std::string config_hash;                // hashConfig(cfg)
    std::string version_salt;               // e.g. "sa-1.0.0;lc-14.0.6"
};

// Resolves the directory cache entries live in. Creates it if missing.
// `explicit_dir` (e.g. from --cache-dir) wins over the env var which wins
// over the OS default.
std::filesystem::path resolveCacheDir(const std::filesystem::path& explicit_dir = {});

// Stable 64-bit hex string for a key. Filenames are this + ".json".
std::string makeKeyHash(const CacheKey& key);

// Hashes the config fields that affect analysis output. Two configs that
// differ only in cosmetic fields (log level, output format) produce the
// same hash, since those don't change AnalysisResult.
std::string hashConfig(const core::Config& cfg);

// JSON-string cache (the primary API). Cache stores the emitted JSON output
// directly, not the AnalysisResult struct — avoids needing a fromJson and
// matches the CLI's actual use case (emit JSON to stdout).
//
// Returns the cached JSON string on HIT. Returns std::nullopt on:
//   * cache file missing
//   * cache file corrupt / wrong schema_version
//   * salt or config_hash mismatch
//   * input file or compile_commands newer than entry's built_at_ns
//   * any dependency missing or newer than built_at_ns
// Never throws — any I/O / parse error treated as MISS.
std::optional<std::string> lookupJson(const std::filesystem::path& cache_dir, const CacheKey& key);

// Store the emitted JSON. Atomic via temp-file + rename. Best-effort: silently
// no-op on I/O error since the parse already succeeded.
// `dependencies` should be the abs paths returned via
// ParseFileOptions::out_inclusions (input file itself excluded).
void storeJson(const std::filesystem::path& cache_dir,
               const CacheKey& key,
               const std::string& analysis_json,
               const std::vector<std::filesystem::path>& dependencies);

// Scan an emitted-JSON string for at least one struct with `bytes_saved > 0`.
// Used by the CLI's `--strict` exit-code path on a cache hit, so a stale
// "wasteful" cached result still fails the gate without re-parsing the source.
// Returns false on any JSON-parse error (treat unparseable cache as benign).
bool cachedJsonHasReorderSavings(const std::string& analysis_json);

// Reserved for a future AnalysisResult round-trip API (needs fromJson, which
// the codebase doesn't have yet). Currently both stubs no-op.
std::optional<core::AnalysisResult> lookup(const std::filesystem::path& cache_dir,
                                           const CacheKey& key);
void store(const std::filesystem::path& cache_dir,
           const CacheKey& key,
           const core::AnalysisResult& result,
           const std::vector<std::filesystem::path>& dependencies);

} // namespace cli::cache
