#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/diagnostic.hpp"

namespace core
{

// JSON-mirroring layout shapes — ADR-0003.
//
// `EmittedFieldLayout` and `EmittedLayout` are the on-the-wire representations
// that the JSON reporter serializes. They are computed by the pipeline
// orchestrator from the lower-level types (StructLayout, FieldInfo,
// OptimizationResult).

struct EmittedFieldLayout
{
    std::string                name;
    std::string                type;            // human-readable type spelling
    std::string                kind;            // "primitive" | "pointer" | "array" | "bitfield" | "custom-*"
    std::size_t                size            = 0;
    std::size_t                alignment       = 1;
    std::size_t                offset          = 0;
    std::size_t                padding_before  = 0;
    std::size_t                original_index  = 0;
    std::optional<std::size_t> source_line;
};

struct EmittedLayout
{
    std::size_t                       total_size         = 0;
    std::size_t                       total_alignment    = 1;
    std::size_t                       total_padding      = 0;
    std::size_t                       useful_data_size   = 0;
    double                            padding_percentage = 0.0;
    std::size_t                       trailing_padding   = 0;
    std::vector<EmittedFieldLayout>   fields;
};

struct StructAnalysis
{
    std::string                    name;
    std::optional<std::string>     qualified_name;
    std::string                    kind = "struct";    // "struct" | "class" | "union"
    SourceLocation                 source_location;

    EmittedLayout                  original;
    std::optional<EmittedLayout>   optimized;
    std::optional<std::size_t>     bytes_saved;
    bool                           is_already_optimal = false;

    // Suggested reordered field names (original_index order, post-optimization).
    std::optional<std::vector<std::string>> suggested_order;
};

struct GeneratorInfo
{
    std::string name    = "struct-align-optimizer";
    std::string version = "1.0.0";
    std::string variant = "lightweight"; // "lightweight" (Variant A) | "libclang" (Variant B)
};

struct InputInfo
{
    std::string file;
    std::string analyzed_at; // ISO 8601 UTC
};

// Universal result type — ADR-0007 "errors are data".
//
// Convention: errors.empty() is the success predicate. Functions returning
// AnalysisResult never throw on user input; all failure modes appear here.
struct AnalysisResult
{
    std::string                  schema_version = "1.0.0";
    GeneratorInfo                generator;
    std::string                  platform; // "x86_64-linux" | "x86_64-windows" | "x86_32"
    InputInfo                    input;
    std::vector<StructAnalysis>  structs;
    std::vector<Diagnostic>      warnings; // info severity also lives here
    std::vector<Diagnostic>      errors;
};

} // namespace core
