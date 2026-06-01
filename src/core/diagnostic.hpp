#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace core
{

// Severity uses PascalCase enum values to avoid clashing with the `ERROR`
// macro defined by <wingdi.h> on Windows (a common indirect include via
// <windows.h>). See ADR-0009 portability notes.
enum class Severity : std::uint8_t
{
    Info = 0,
    Warning = 1,
    Error = 2
};

struct SourceLocation
{
    std::string file;
    std::size_t line = 0;
    std::size_t column = 0;
};

// Public-facing diagnostic per ADR-0003. Stable on-the-wire shape; constructor
// callers in core append these to AnalysisResult / OptimizationResult.
struct Diagnostic
{
    std::string code; // stable, machine-readable (ADR-0003)
    Severity severity = Severity::Warning;
    std::string message; // human-readable, English (ADR-0009)
    SourceLocation location;
    std::optional<std::string> struct_name;
    std::optional<std::string> field_name;
};

// Stable diagnostic codes — ADR-0003, ADR-0010, ADR-0012.
// Codes are never renamed or repurposed; new codes are additive.
namespace diag
{
// Errors
inline constexpr std::string_view PARSE_ERROR = "PARSE_ERROR";
inline constexpr std::string_view IO_ERROR = "IO_ERROR";
inline constexpr std::string_view INTERNAL_ERROR = "INTERNAL_ERROR";
inline constexpr std::string_view LIBCLANG_NOT_FOUND = "LIBCLANG_NOT_FOUND";
inline constexpr std::string_view TIMEOUT = "TIMEOUT";

// Warnings
inline constexpr std::string_view UNKNOWN_TYPE = "UNKNOWN_TYPE";
inline constexpr std::string_view UNSUPPORTED_FEATURE = "UNSUPPORTED_FEATURE";
inline constexpr std::string_view BITFIELD_DETECTED = "BITFIELD_DETECTED";
inline constexpr std::string_view INHERITANCE_IGNORED = "INHERITANCE_IGNORED";

// Emitted when a single non-virtual base IS modeled but the base's layout
// could not be found in the in-file cascade — usually because the base is
// declared in another translation unit. Falls back to "no optimization".
inline constexpr std::string_view INHERITANCE_UNRESOLVABLE = "INHERITANCE_UNRESOLVABLE";

// Emitted for multiple or virtual inheritance, or for the polymorphic-derived
// + inheritance combo — these need v2.0's non-linear layout algo
// (ADR-0012 §"Inheritance").
inline constexpr std::string_view INHERITANCE_UNSUPPORTED = "INHERITANCE_UNSUPPORTED";
inline constexpr std::string_view VIRTUAL_METHOD_DETECTED = "VIRTUAL_METHOD_DETECTED";
inline constexpr std::string_view STRUCT_PACKING_ENFORCED = "STRUCT_PACKING_ENFORCED";
inline constexpr std::string_view PRAGMA_PACK_DETECTED = "PRAGMA_PACK_DETECTED";
inline constexpr std::string_view PACKED_ATTRIBUTE_DETECTED = "PACKED_ATTRIBUTE_DETECTED";
inline constexpr std::string_view TEMPLATE_INSTANCE_REQUIRED = "TEMPLATE_INSTANCE_REQUIRED";
inline constexpr std::string_view STDLIB_HEURISTIC = "STDLIB_HEURISTIC";
inline constexpr std::string_view EMPTY_STRUCT = "EMPTY_STRUCT";
inline constexpr std::string_view ANONYMOUS_STRUCT = "ANONYMOUS_STRUCT";
inline constexpr std::string_view MULTIPLE_DECL_ON_LINE = "MULTIPLE_DECL_ON_LINE";
inline constexpr std::string_view COMPILE_DB_MISSING = "COMPILE_DB_MISSING";
inline constexpr std::string_view ANNOTATION_PARSE_ERROR = "ANNOTATION_PARSE_ERROR";
inline constexpr std::string_view NO_UNIQUE_ADDRESS_DETECTED = "NO_UNIQUE_ADDRESS_DETECTED";

// Info
inline constexpr std::string_view ANNOTATION_OVERRIDE_USED = "ANNOTATION_OVERRIDE_USED";
inline constexpr std::string_view REGISTRY_OVERRIDE_USED = "REGISTRY_OVERRIDE_USED";
inline constexpr std::string_view IN_FILE_CASCADE_USED = "IN_FILE_CASCADE_USED";
inline constexpr std::string_view STATIC_FIELD_SKIPPED = "STATIC_FIELD_SKIPPED";
inline constexpr std::string_view METHOD_SKIPPED = "METHOD_SKIPPED";
} // namespace diag

} // namespace core
