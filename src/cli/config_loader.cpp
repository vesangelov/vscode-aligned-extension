#include "cli/config_loader.hpp"

#include "core/diagnostic.hpp"
#include "core/log.hpp"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace cli
{

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace
{

core::Diagnostic make_diag(std::string_view code,
                           core::Severity severity,
                           std::string message,
                           std::string file = "",
                           std::size_t line = 0)
{
    core::Diagnostic d;
    d.code = std::string(code);
    d.severity = severity;
    d.message = std::move(message);
    d.location.file = std::move(file);
    d.location.line = line;
    d.location.column = 0;
    return d;
}

void emit(core::AnalysisResult& dst, core::Diagnostic d)
{
    if (d.severity == core::Severity::Error)
        dst.errors.push_back(std::move(d));
    else
        dst.warnings.push_back(std::move(d));
}

// ─── string → enum conversions ───────────────────────────────────────────────

std::optional<TargetPlatform> parsePlatform(std::string_view s)
{
    if (s == "x86_64-linux")
        return TargetPlatform::X86_64_LINUX;
    if (s == "x86_64-windows")
        return TargetPlatform::X86_64_WINDOWS;
    if (s == "x86_32")
        return TargetPlatform::X86_32;
    return std::nullopt;
}

std::optional<core::Variant> parseVariant(std::string_view s)
{
    if (s == "lightweight")
        return core::Variant::Lightweight;
    if (s == "libclang")
        return core::Variant::Libclang;
    return std::nullopt;
}

std::optional<core::StdlibImpl> parseStdlibImpl(std::string_view s)
{
    if (s == "libstdcxx")
        return core::StdlibImpl::Libstdcxx;
    if (s == "libcxx")
        return core::StdlibImpl::Libcxx;
    if (s == "msvc-stl")
        return core::StdlibImpl::MsvcStl;
    return std::nullopt;
}

std::optional<core::OutputFormat> parseOutputFormat(std::string_view s)
{
    if (s == "text")
        return core::OutputFormat::Text;
    if (s == "json")
        return core::OutputFormat::Json;
    return std::nullopt;
}

std::optional<core::log::Level> parseLogLevel(std::string_view s)
{
    if (s == "trace")
        return core::log::Level::Trace;
    if (s == "debug")
        return core::log::Level::Debug;
    if (s == "info")
        return core::log::Level::Info;
    if (s == "warn")
        return core::log::Level::Warn;
    if (s == "error")
        return core::log::Level::Error;
    if (s == "off")
        return core::log::Level::Off;
    return std::nullopt;
}

int extractMajorVersion(const std::string& semver)
{
    auto dot = semver.find('.');
    if (dot == std::string::npos)
        return -1;
    try
    {
        return std::stoi(semver.substr(0, dot));
    }
    catch (...)
    {
        return -1;
    }
}

std::optional<std::string> getEnv(const char* name)
{
    if (const char* v = std::getenv(name); v != nullptr)
        return std::string(v);
    return std::nullopt;
}

// ─── env var loading (layer 2) ───────────────────────────────────────────────

void mergeEnvVars(core::Config& cfg, core::AnalysisResult& diags)
{
    if (auto v = getEnv("STRUCT_ALIGN_PLATFORM"))
    {
        if (auto p = parsePlatform(*v))
            cfg.platform = *p;
        else
            emit(diags,
                 make_diag(core::diag::INTERNAL_ERROR,
                           core::Severity::Warning,
                           "STRUCT_ALIGN_PLATFORM has invalid value: " + *v));
    }
    if (auto v = getEnv("STRUCT_ALIGN_VARIANT"))
    {
        if (auto p = parseVariant(*v))
            cfg.variant = *p;
        else
            emit(diags,
                 make_diag(core::diag::INTERNAL_ERROR,
                           core::Severity::Warning,
                           "STRUCT_ALIGN_VARIANT has invalid value: " + *v));
    }
    if (auto v = getEnv("STRUCT_ALIGN_STDLIB_IMPL"))
    {
        if (auto p = parseStdlibImpl(*v))
            cfg.stdlib_impl = *p;
        else
            emit(diags,
                 make_diag(core::diag::INTERNAL_ERROR,
                           core::Severity::Warning,
                           "STRUCT_ALIGN_STDLIB_IMPL has invalid value: " + *v));
    }
    if (auto v = getEnv("STRUCT_ALIGN_LIBCLANG__PATH"))
        cfg.libclang.path = *v;
    if (auto v = getEnv("STRUCT_ALIGN_LIBCLANG__COMPILE_COMMANDS"))
        cfg.libclang.compile_commands = *v;
    if (auto v = getEnv("STRUCT_ALIGN_LOGGING__LEVEL"))
    {
        if (auto p = parseLogLevel(*v))
            cfg.logging.level = *p;
        else
            emit(diags,
                 make_diag(core::diag::INTERNAL_ERROR,
                           core::Severity::Warning,
                           "STRUCT_ALIGN_LOGGING__LEVEL has invalid value: " + *v));
    }
}

// ─── JSON file loading (layers 3, 4) ─────────────────────────────────────────

void mergeJsonObject(core::Config& cfg,
                     const json& j,
                     const std::string& source_path,
                     core::AnalysisResult& diags)
{
    // Schema version — same major required.
    if (j.contains("schema_version"))
    {
        if (!j["schema_version"].is_string())
        {
            emit(diags,
                 make_diag(core::diag::INTERNAL_ERROR,
                           core::Severity::Error,
                           "schema_version must be a string",
                           source_path));
            return;
        }
        std::string sv = j["schema_version"].get<std::string>();
        int major = extractMajorVersion(sv);
        if (major != 1)
        {
            emit(diags,
                 make_diag(core::diag::INTERNAL_ERROR,
                           core::Severity::Error,
                           "Incompatible schema_version " + sv + " (expected major version 1)",
                           source_path));
            return;
        }
    }

    if (j.contains("platform") && j["platform"].is_string())
    {
        std::string s = j["platform"];
        if (auto p = parsePlatform(s))
            cfg.platform = *p;
        else
            emit(diags,
                 make_diag(core::diag::INTERNAL_ERROR,
                           core::Severity::Warning,
                           "Invalid platform '" + s + "'",
                           source_path));
    }
    if (j.contains("variant") && j["variant"].is_string())
    {
        std::string s = j["variant"];
        if (auto p = parseVariant(s))
            cfg.variant = *p;
        else
            emit(diags,
                 make_diag(core::diag::INTERNAL_ERROR,
                           core::Severity::Warning,
                           "Invalid variant '" + s + "'",
                           source_path));
    }
    if (j.contains("stdlib_impl") && j["stdlib_impl"].is_string())
    {
        std::string s = j["stdlib_impl"];
        if (auto p = parseStdlibImpl(s))
            cfg.stdlib_impl = *p;
        else
            emit(diags,
                 make_diag(core::diag::INTERNAL_ERROR,
                           core::Severity::Warning,
                           "Invalid stdlib_impl '" + s + "'",
                           source_path));
    }

    // types — object merge across cascade layers (later overrides per name).
    if (j.contains("types") && j["types"].is_object())
    {
        for (auto it = j["types"].begin(); it != j["types"].end(); ++it)
        {
            const auto& v = it.value();
            if (!v.is_object() || !v.contains("size") || !v.contains("align"))
            {
                emit(diags,
                     make_diag(core::diag::INTERNAL_ERROR,
                               core::Severity::Warning,
                               "types entry '" + it.key() + "' is missing size/align",
                               source_path));
                continue;
            }
            core::ConfigTypeEntry e;
            e.size = v["size"].get<std::size_t>();
            e.align = v["align"].get<std::size_t>();
            cfg.types[it.key()] = e;
        }
    }

    if (j.contains("libclang") && j["libclang"].is_object())
    {
        const auto& lc = j["libclang"];
        if (lc.contains("path") && lc["path"].is_string())
            cfg.libclang.path = lc["path"].get<std::string>();
        if (lc.contains("compile_commands") && lc["compile_commands"].is_string())
            cfg.libclang.compile_commands = lc["compile_commands"].get<std::string>();
        if (lc.contains("timeout_seconds") && lc["timeout_seconds"].is_number_integer())
            cfg.libclang.timeout_seconds = lc["timeout_seconds"].get<std::size_t>();
    }

    if (j.contains("logging") && j["logging"].is_object())
    {
        const auto& lg = j["logging"];
        if (lg.contains("level") && lg["level"].is_string())
        {
            std::string s = lg["level"];
            if (auto p = parseLogLevel(s))
                cfg.logging.level = *p;
            else
                emit(diags,
                     make_diag(core::diag::INTERNAL_ERROR,
                               core::Severity::Warning,
                               "Invalid logging.level '" + s + "'",
                               source_path));
        }
    }

    if (j.contains("output") && j["output"].is_object())
    {
        const auto& o = j["output"];
        if (o.contains("format") && o["format"].is_string())
        {
            std::string s = o["format"];
            if (auto p = parseOutputFormat(s))
                cfg.output.format = *p;
            else
                emit(diags,
                     make_diag(core::diag::INTERNAL_ERROR,
                               core::Severity::Warning,
                               "Invalid output.format '" + s + "'",
                               source_path));
        }
        if (o.contains("padding_percentage_threshold") &&
            o["padding_percentage_threshold"].is_number())
        {
            cfg.output.padding_percentage_threshold =
                o["padding_percentage_threshold"].get<double>();
        }
    }
}

void mergeJsonFile(core::Config& cfg, const std::string& path, core::AnalysisResult& diags)
{
    std::ifstream f(path);
    if (!f.is_open())
    {
        emit(diags,
             make_diag(core::diag::IO_ERROR,
                       core::Severity::Warning,
                       "Could not open config file: " + path));
        return;
    }

    json j;
    try
    {
        f >> j;
    }
    catch (const json::parse_error& e)
    {
        emit(diags,
             make_diag(core::diag::IO_ERROR,
                       core::Severity::Error,
                       std::string("Malformed JSON: ") + e.what(),
                       path));
        return;
    }

    if (!j.is_object())
    {
        emit(diags,
             make_diag(core::diag::INTERNAL_ERROR,
                       core::Severity::Error,
                       "Config root must be an object",
                       path));
        return;
    }

    mergeJsonObject(cfg, j, path, diags);
}

// ─── project config walk-up ──────────────────────────────────────────────────

std::optional<std::string> walkUpForProjectConfig(const std::string& start_dir)
{
    fs::path dir = start_dir.empty() ? fs::current_path() : fs::path(start_dir);
    std::error_code ec;
    if (!dir.is_absolute())
        dir = fs::absolute(dir, ec);

    while (true)
    {
        for (const char* candidate : { "struct-align.config.json", ".struct-align.json" })
        {
            fs::path p = dir / candidate;
            if (fs::exists(p, ec) && fs::is_regular_file(p, ec))
                return p.string();
        }
        // Stop at .git, explicit boundary marker, or filesystem root.
        if (fs::exists(dir / ".git", ec) || fs::exists(dir / ".struct-align-root", ec))
            return std::nullopt;
        if (!dir.has_parent_path() || dir.parent_path() == dir)
            return std::nullopt;
        dir = dir.parent_path();
    }
}

std::optional<std::string> userConfigPath()
{
#if defined(_WIN32)
    if (auto appdata = getEnv("APPDATA"))
        return *appdata + "\\struct-align\\config.json";
    return std::nullopt;
#else
    if (auto xdg = getEnv("XDG_CONFIG_HOME"))
        return *xdg + "/struct-align/config.json";
    if (auto home = getEnv("HOME"))
        return *home + "/.config/struct-align/config.json";
    return std::nullopt;
#endif
}

// ─── CLI overrides (layer 1) ─────────────────────────────────────────────────

void mergeCliOverrides(core::Config& cfg, const ConfigSources& sources, core::AnalysisResult& diags)
{
    auto apply = [&](const std::string& key, const std::string& value)
    {
        if (key == "platform")
        {
            if (auto p = parsePlatform(value))
                cfg.platform = *p;
            else
                emit(diags,
                     make_diag(core::diag::INTERNAL_ERROR,
                               core::Severity::Warning,
                               "Invalid --platform value: " + value));
        }
        else if (key == "variant")
        {
            if (auto p = parseVariant(value))
                cfg.variant = *p;
            else
                emit(diags,
                     make_diag(core::diag::INTERNAL_ERROR,
                               core::Severity::Warning,
                               "Invalid --variant value: " + value));
        }
        else if (key == "stdlib_impl")
        {
            if (auto p = parseStdlibImpl(value))
                cfg.stdlib_impl = *p;
            else
                emit(diags,
                     make_diag(core::diag::INTERNAL_ERROR,
                               core::Severity::Warning,
                               "Invalid --stdlib-impl value: " + value));
        }
        else if (key == "libclang.path")
            cfg.libclang.path = value;
        else if (key == "libclang.compile_commands")
            cfg.libclang.compile_commands = value;
        else if (key == "libclang.timeout_seconds")
        {
            try
            {
                cfg.libclang.timeout_seconds = std::stoul(value);
            }
            catch (...)
            {
                emit(diags,
                     make_diag(core::diag::INTERNAL_ERROR,
                               core::Severity::Warning,
                               "Invalid --timeout value: " + value));
            }
        }
        else if (key == "logging.level")
        {
            if (auto p = parseLogLevel(value))
                cfg.logging.level = *p;
            else
                emit(diags,
                     make_diag(core::diag::INTERNAL_ERROR,
                               core::Severity::Warning,
                               "Invalid --log-level value: " + value));
        }
        else if (key == "output.format")
        {
            if (auto p = parseOutputFormat(value))
                cfg.output.format = *p;
        }
        else if (key == "output.padding_percentage_threshold")
        {
            try
            {
                cfg.output.padding_percentage_threshold = std::stod(value);
            }
            catch (...)
            {
                emit(diags,
                     make_diag(core::diag::INTERNAL_ERROR,
                               core::Severity::Warning,
                               "Invalid --threshold value: " + value));
            }
        }
        else if (key == "cache.enabled")
        {
            cfg.cache.enabled = (value == "true" || value == "1");
        }
        else if (key == "cache.dir")
        {
            cfg.cache.dir = value;
        }
        else if (key == "output.strict")
        {
            cfg.output.strict = (value == "true" || value == "1");
        }
        else if (key == "help" || key == "version")
        {
            // Recorded; CLI main.cpp handles these (will short-circuit before
            // analysis). No config field to set.
        }
        else
        {
            emit(diags,
                 make_diag(core::diag::INTERNAL_ERROR,
                           core::Severity::Warning,
                           "Unknown CLI flag: --" + key));
        }
    };

    for (const auto& [k, v] : sources.cli_overrides)
        apply(k, v);

    for (const auto& [name, entry] : sources.cli_types)
        cfg.types[name] = entry;
}

} // anonymous namespace

// ─── public API ──────────────────────────────────────────────────────────────

HostInfo detectHost()
{
    HostInfo h{ TargetPlatform::X86_64_LINUX, core::StdlibImpl::Libstdcxx };
#if defined(__linux__)
    h.platform = TargetPlatform::X86_64_LINUX;
    h.stdlib = core::StdlibImpl::Libstdcxx;
#elif defined(__APPLE__)
    // Mac x64 ABI for our types matches Linux (long=8, long double=16, ptr=8).
    h.platform = TargetPlatform::X86_64_LINUX;
    h.stdlib = core::StdlibImpl::Libcxx;
#elif defined(_WIN32)
    h.platform = TargetPlatform::X86_64_WINDOWS;
    h.stdlib = core::StdlibImpl::MsvcStl;
#endif
    return h;
}

ConfigSources parseCliArgs(int argc,
                           char** argv,
                           std::optional<std::string>& out_input_file,
                           core::AnalysisResult& diagnostics)
{
    ConfigSources s;
    out_input_file.reset();

    auto map_long_to_key = [](std::string_view flag) -> std::string
    {
        if (flag == "platform")
            return "platform";
        if (flag == "variant")
            return "variant";
        if (flag == "stdlib-impl")
            return "stdlib_impl";
        if (flag == "libclang-path")
            return "libclang.path";
        if (flag == "compile-commands")
            return "libclang.compile_commands";
        if (flag == "timeout")
            return "libclang.timeout_seconds";
        if (flag == "log-level")
            return "logging.level";
        if (flag == "threshold")
            return "output.padding_percentage_threshold";
        if (flag == "cache-dir")
            return "cache.dir";
        return std::string{ flag };
    };

    for (int i = 1; i < argc; ++i)
    {
        std::string arg = argv[i];

        if (arg == "--no-config")
        {
            s.skip_config_files = true;
            continue;
        }
        if (arg == "--json")
        {
            s.cli_overrides["output.format"] = "json";
            continue;
        }
        if (arg == "--cache")
        {
            s.cli_overrides["cache.enabled"] = "true";
            continue;
        }
        if (arg == "--no-cache")
        {
            s.cli_overrides["cache.enabled"] = "false";
            continue;
        }
        if (arg == "--strict")
        {
            s.cli_overrides["output.strict"] = "true";
            continue;
        }
        if (arg == "--help" || arg == "--version")
        {
            s.cli_overrides[arg.substr(2)] = "true";
            continue;
        }

        if (arg.rfind("--", 0) == 0)
        {
            std::string body = arg.substr(2);
            std::string key, value;
            auto eq = body.find('=');
            if (eq != std::string::npos)
            {
                key = body.substr(0, eq);
                value = body.substr(eq + 1);
            }
            else
            {
                if (i + 1 >= argc)
                {
                    emit(diagnostics,
                         make_diag(core::diag::INTERNAL_ERROR,
                                   core::Severity::Error,
                                   "CLI flag --" + body + " requires a value"));
                    continue;
                }
                key = body;
                value = argv[++i];
            }

            if (key == "config")
            {
                s.explicit_config_path = value;
                continue;
            }
            if (key == "type")
            {
                // --type Name=size,align
                auto eqpos = value.find('=');
                if (eqpos == std::string::npos)
                {
                    emit(diagnostics,
                         make_diag(core::diag::INTERNAL_ERROR,
                                   core::Severity::Warning,
                                   "Invalid --type value (expected Name=size,align): " + value));
                    continue;
                }
                std::string name = value.substr(0, eqpos);
                std::string sz_align = value.substr(eqpos + 1);
                auto comma = sz_align.find(',');
                if (comma == std::string::npos)
                {
                    emit(diagnostics,
                         make_diag(core::diag::INTERNAL_ERROR,
                                   core::Severity::Warning,
                                   "Invalid --type value (expected Name=size,align): " + value));
                    continue;
                }
                try
                {
                    std::size_t size = std::stoul(sz_align.substr(0, comma));
                    std::size_t align = std::stoul(sz_align.substr(comma + 1));
                    s.cli_types[name] = { size, align };
                }
                catch (...)
                {
                    emit(diagnostics,
                         make_diag(core::diag::INTERNAL_ERROR,
                                   core::Severity::Warning,
                                   "Invalid --type numeric values: " + value));
                }
                continue;
            }

            s.cli_overrides[map_long_to_key(key)] = value;
            continue;
        }

        // Positional argument — input file.
        if (out_input_file.has_value())
        {
            emit(diagnostics,
                 make_diag(core::diag::INTERNAL_ERROR,
                           core::Severity::Warning,
                           "Multiple input files provided; using the last one: " + arg));
        }
        out_input_file = arg;
    }

    return s;
}

core::Config loadConfig(const ConfigSources& sources,
                        const HostInfo& host,
                        core::AnalysisResult& diagnostics)
{
    // Layer 5 — defaults, seeded with host.
    core::Config cfg = core::defaultConfig();
    cfg.platform = host.platform;
    cfg.stdlib_impl = host.stdlib;

    // Layer 4 — user-global config.
    if (!sources.skip_config_files)
    {
        std::error_code ec;
        if (auto p = userConfigPath(); p.has_value() && fs::exists(*p, ec))
            mergeJsonFile(cfg, *p, diagnostics);
    }

    // Layer 3 — project config.
    if (!sources.skip_config_files)
    {
        std::optional<std::string> project_path;
        if (sources.explicit_config_path)
            project_path = *sources.explicit_config_path;
        else
            project_path = walkUpForProjectConfig(sources.walk_start_dir);

        std::error_code ec;
        if (project_path.has_value() && fs::exists(*project_path, ec))
            mergeJsonFile(cfg, *project_path, diagnostics);
    }

    // Layer 2 — environment variables.
    mergeEnvVars(cfg, diagnostics);

    // Layer 1 — CLI sources.
    mergeCliOverrides(cfg, sources, diagnostics);

    return cfg;
}

} // namespace cli
