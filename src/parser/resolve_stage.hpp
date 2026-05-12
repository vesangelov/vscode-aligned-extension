#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/analysis_result.hpp"
#include "core/config.hpp"
#include "core/diagnostic.hpp"
#include "core/stdlib_types.hpp"
#include "core/types.hpp"
#include "parser/field_stage.hpp"
#include "parser/lex_stage.hpp"

// Stage 4 of the lightweight parser — type resolution.
// Spec: ADR-0005 §"Resolution pipeline (Variant A)" — eight-step ladder:
//   1. Primitive type table
//   2. Pointer / reference
//   3. Fixed array (recursive into T)
//   4. Inline annotation override (`// @struct-align:`)
//   5. Stdlib heuristic table (ADR-0005)
//   6. In-file cascade (lookup by name in resolved scopes)
//   7. Type registry config (struct-align.config.json)
//   8. UNKNOWN_TYPE — skip + warn

namespace core::parser
{

// What kind of resolution succeeded — feeds the `kind` field in JSON output.
enum class ResolutionKind : std::uint8_t
{
    Primitive,
    Pointer,
    Array,
    Bitfield,
    CustomAnnotated,
    CustomStdlib,
    CustomCascade,
    CustomRegistry
};

struct ResolvedField
{
    FieldInfo      info;     // name + PrimitiveType + TypeInfo + original_index
    ResolutionKind kind;
    std::size_t    source_line = 0;
};

struct ResolveResult
{
    std::vector<ResolvedField> fields;

    // Flags relayed from parsing + resolution
    bool        has_bitfield        = false;
    bool        is_polymorphic      = false;
    bool        has_unknown_type    = false;
    bool        stdlib_used         = false; // → STDLIB_HEURISTIC warning emitted
    bool        annotation_used     = false;
    bool        registry_used       = false;
    bool        cascade_used        = false;
};

// Helper accessible to the resolver: lookup the layout (size + alignment) of
// an in-file scope by simple or qualified name. The pipeline owns the cache.
class CascadeLookup
{
public:
    void put(const std::string& name, std::size_t size, std::size_t alignment)
    {
        sizes_[name] = {size, alignment};
    }

    std::optional<std::pair<std::size_t, std::size_t>> find(const std::string& name) const
    {
        auto it = sizes_.find(name);
        if (it == sizes_.end()) return std::nullopt;
        return it->second;
    }

private:
    std::unordered_map<std::string, std::pair<std::size_t, std::size_t>> sizes_;
};

namespace detail
{

inline std::string joinTokens(const std::vector<std::string>& toks)
{
    std::string s;
    for (std::size_t i = 0; i < toks.size(); ++i)
    {
        if (i > 0) s += ' ';
        s += toks[i];
    }
    return s;
}

// Same primitive-type table as scope_stage's recognizer, copied here so the
// resolver doesn't depend on scope_stage's private detail namespace.
inline std::optional<PrimitiveType> recognizePrimitiveType(const std::string& combined)
{
    static const std::map<std::string, PrimitiveType> table = {
        {"bool",                PrimitiveType::BOOL},
        {"char",                PrimitiveType::CHAR},
        {"signed char",         PrimitiveType::CHAR},
        {"unsigned char",       PrimitiveType::UCHAR},
        {"short",               PrimitiveType::SHORT},
        {"signed short",        PrimitiveType::SHORT},
        {"short int",           PrimitiveType::SHORT},
        {"signed short int",    PrimitiveType::SHORT},
        {"unsigned short",      PrimitiveType::USHORT},
        {"unsigned short int",  PrimitiveType::USHORT},
        {"int",                 PrimitiveType::INT},
        {"signed",              PrimitiveType::INT},
        {"signed int",          PrimitiveType::INT},
        {"unsigned",            PrimitiveType::UINT},
        {"unsigned int",        PrimitiveType::UINT},
        {"long",                PrimitiveType::LONG},
        {"long int",            PrimitiveType::LONG},
        {"signed long",         PrimitiveType::LONG},
        {"signed long int",     PrimitiveType::LONG},
        {"unsigned long",       PrimitiveType::ULONG},
        {"unsigned long int",   PrimitiveType::ULONG},
        {"long long",           PrimitiveType::LONGLONG},
        {"long long int",       PrimitiveType::LONGLONG},
        {"signed long long",    PrimitiveType::LONGLONG},
        {"unsigned long long",  PrimitiveType::ULONGLONG},
        {"float",               PrimitiveType::FLOAT},
        {"double",              PrimitiveType::DOUBLE},
        {"long double",         PrimitiveType::LONG_DOUBLE},
        {"int8_t",              PrimitiveType::INT8},
        {"uint8_t",             PrimitiveType::UINT8},
        {"int16_t",             PrimitiveType::INT16},
        {"uint16_t",            PrimitiveType::UINT16},
        {"int32_t",             PrimitiveType::INT32},
        {"uint32_t",            PrimitiveType::UINT32},
        {"int64_t",             PrimitiveType::INT64},
        {"uint64_t",            PrimitiveType::UINT64},
        {"size_t",              PrimitiveType::SIZE_T},
        {"ptrdiff_t",           PrimitiveType::PTRDIFF_T},
        {"std :: size_t",       PrimitiveType::SIZE_T},
        {"std :: ptrdiff_t",    PrimitiveType::PTRDIFF_T},
        {"std :: int8_t",       PrimitiveType::INT8},
        {"std :: uint8_t",      PrimitiveType::UINT8},
        {"std :: int16_t",      PrimitiveType::INT16},
        {"std :: uint16_t",     PrimitiveType::UINT16},
        {"std :: int32_t",      PrimitiveType::INT32},
        {"std :: uint32_t",     PrimitiveType::UINT32},
        {"std :: int64_t",      PrimitiveType::INT64},
        {"std :: uint64_t",     PrimitiveType::UINT64},
    };

    auto it = table.find(combined);
    if (it != table.end()) return it->second;
    return std::nullopt;
}

inline core::Diagnostic makeDiag(std::string_view code,
                                 core::Severity sev,
                                 std::string msg,
                                 const std::string& filename,
                                 std::size_t line,
                                 std::optional<std::string> struct_name = {},
                                 std::optional<std::string> field_name  = {})
{
    core::Diagnostic d;
    d.code            = std::string(code);
    d.severity        = sev;
    d.message         = std::move(msg);
    d.location.file   = filename;
    d.location.line   = line;
    d.struct_name     = std::move(struct_name);
    d.field_name      = std::move(field_name);
    return d;
}

} // namespace detail

class TypeResolver
{
public:
    TypeResolver(TargetPlatform                                 platform,
                 core::StdlibImpl                               stdlib_impl,
                 const std::map<std::string, PrimitiveType>&    typedefs,
                 const std::map<std::string, core::ConfigTypeEntry>& registry,
                 const std::vector<Annotation>&                 annotations,
                 const CascadeLookup&                           cascade)
        : platform_(platform)
        , stdlib_impl_(stdlib_impl)
        , typedefs_(typedefs)
        , registry_(registry)
        , cascade_(cascade)
    {
        // Index annotations by the line they apply to (annotation_line + 1).
        for (const auto& a : annotations)
            annotations_by_field_line_[a.line + 1] = a;
    }

    ResolveResult resolveAll(const FieldsResult&            parsed,
                              const std::string&            scope_name,
                              const std::string&            filename,
                              core::AnalysisResult&         diagnostics) const
    {
        ResolveResult result;
        result.has_bitfield   = parsed.has_bitfield;
        result.is_polymorphic = parsed.is_polymorphic;

        std::size_t order_index = 0;
        for (const auto& f : parsed.fields)
        {
            auto rf = resolveOne(f, scope_name, filename, diagnostics, order_index);
            if (rf.has_value())
            {
                result.fields.push_back(*rf);
                ++order_index;
                if (rf->kind == ResolutionKind::CustomStdlib)    result.stdlib_used     = true;
                if (rf->kind == ResolutionKind::CustomAnnotated) result.annotation_used = true;
                if (rf->kind == ResolutionKind::CustomRegistry)  result.registry_used   = true;
                if (rf->kind == ResolutionKind::CustomCascade)   result.cascade_used    = true;
            }
            else
            {
                result.has_unknown_type = true;
            }
        }

        // Aggregate info diagnostics (emitted once each).
        if (result.stdlib_used)
        {
            diagnostics.warnings.push_back(detail::makeDiag(
                core::diag::STDLIB_HEURISTIC, core::Severity::Warning,
                "Struct '" + scope_name + "' uses stdlib heuristic types; "
                "size depends on stdlib implementation (libstdc++/libc++/MSVC).",
                filename, /*line=*/0, scope_name));
        }
        if (result.annotation_used)
        {
            diagnostics.warnings.push_back(detail::makeDiag(
                core::diag::ANNOTATION_OVERRIDE_USED, core::Severity::Info,
                "Struct '" + scope_name + "' has fields with `@struct-align:` overrides",
                filename, /*line=*/0, scope_name));
        }
        if (result.cascade_used)
        {
            diagnostics.warnings.push_back(detail::makeDiag(
                core::diag::IN_FILE_CASCADE_USED, core::Severity::Info,
                "Struct '" + scope_name + "' references in-file types resolved by cascade",
                filename, /*line=*/0, scope_name));
        }
        if (result.registry_used)
        {
            diagnostics.warnings.push_back(detail::makeDiag(
                core::diag::REGISTRY_OVERRIDE_USED, core::Severity::Info,
                "Struct '" + scope_name + "' uses types from the config registry",
                filename, /*line=*/0, scope_name));
        }

        return result;
    }

private:
    std::optional<ResolvedField> resolveOne(const ParsedField&  f,
                                             const std::string&  scope_name,
                                             const std::string&  filename,
                                             core::AnalysisResult& diags,
                                             std::size_t         order_index) const
    {
        // Bitfield is handled upstream (Stage 3 marks struct, doesn't emit
        // bitfield fields). If somehow it slips through, skip.
        if (f.is_bitfield) return std::nullopt;

        // Layer 4 (priority over primitives only for non-pointer fields): inline
        // annotation override — applies to the immediately following line.
        auto annot_it = annotations_by_field_line_.find(f.source_line);
        if (annot_it != annotations_by_field_line_.end())
        {
            ResolvedField rf;
            rf.info.name            = f.name;
            rf.info.type            = PrimitiveType::CUSTOM_TYPE;
            rf.info.type_info.size  = annot_it->second.size;
            rf.info.type_info.alignment = annot_it->second.alignment;
            rf.info.original_index  = order_index;
            rf.kind                 = ResolutionKind::CustomAnnotated;
            rf.source_line          = f.source_line;
            return rf;
        }

        // Layer 2: pointer / reference. Pointers don't depend on their pointee.
        if (f.is_pointer || f.is_reference)
        {
            const TypeInfo ti = getTypeInfo(PrimitiveType::POINTER, platform_);
            ResolvedField rf;
            rf.info.name           = f.name;
            rf.info.type           = PrimitiveType::POINTER;
            rf.info.type_info      = applyArrayDims(ti, f.array_dims);
            rf.info.original_index = order_index;
            rf.kind                = f.array_dims.empty()
                                     ? ResolutionKind::Pointer
                                     : ResolutionKind::Array;
            rf.source_line         = f.source_line;
            return rf;
        }

        // Layer 1: primitive type table — by combined token string.
        const std::string combined = detail::joinTokens(stripQualifiers(f.base_type_tokens));
        if (auto p = detail::recognizePrimitiveType(combined))
        {
            const TypeInfo ti = getTypeInfo(*p, platform_);
            ResolvedField rf;
            rf.info.name           = f.name;
            rf.info.type           = *p;
            rf.info.type_info      = applyArrayDims(ti, f.array_dims);
            rf.info.original_index = order_index;
            rf.kind                = f.array_dims.empty()
                                     ? ResolutionKind::Primitive
                                     : ResolutionKind::Array;
            rf.source_line         = f.source_line;
            return rf;
        }

        // Typedef pre-pass (resolves to primitive). Treat as layer 1.5: if a
        // typedef name is encountered, look it up.
        if (f.base_type_tokens.size() == 1)
        {
            auto td = typedefs_.find(f.base_type_tokens.front());
            if (td != typedefs_.end())
            {
                const TypeInfo ti = getTypeInfo(td->second, platform_);
                ResolvedField rf;
                rf.info.name           = f.name;
                rf.info.type           = td->second;
                rf.info.type_info      = applyArrayDims(ti, f.array_dims);
                rf.info.original_index = order_index;
                rf.kind                = f.array_dims.empty()
                                         ? ResolutionKind::Primitive
                                         : ResolutionKind::Array;
                rf.source_line         = f.source_line;
                return rf;
            }
        }

        // Layer 5: stdlib heuristic table.
        if (auto st = tryStdlib(combined))
        {
            ResolvedField rf;
            rf.info.name           = f.name;
            rf.info.type           = PrimitiveType::CUSTOM_TYPE;
            rf.info.type_info      = applyArrayDims({st->size, st->alignment}, f.array_dims);
            rf.info.original_index = order_index;
            rf.kind                = ResolutionKind::CustomStdlib;
            rf.source_line         = f.source_line;
            return rf;
        }

        // Layer 6: in-file cascade (lookup by simple name in resolved scopes).
        if (auto cc = cascade_.find(combined))
        {
            ResolvedField rf;
            rf.info.name           = f.name;
            rf.info.type           = PrimitiveType::CUSTOM_TYPE;
            rf.info.type_info      = applyArrayDims({cc->first, cc->second}, f.array_dims);
            rf.info.original_index = order_index;
            rf.kind                = ResolutionKind::CustomCascade;
            rf.source_line         = f.source_line;
            return rf;
        }

        // Layer 7: type registry config.
        auto reg = registry_.find(combined);
        if (reg != registry_.end())
        {
            ResolvedField rf;
            rf.info.name           = f.name;
            rf.info.type           = PrimitiveType::CUSTOM_TYPE;
            rf.info.type_info      = applyArrayDims({reg->second.size, reg->second.align},
                                                    f.array_dims);
            rf.info.original_index = order_index;
            rf.kind                = ResolutionKind::CustomRegistry;
            rf.source_line         = f.source_line;
            return rf;
        }

        // Layer 8: unknown type — emit warning + skip.
        diags.warnings.push_back(detail::makeDiag(
            core::diag::UNKNOWN_TYPE, core::Severity::Warning,
            "Type '" + combined + "' could not be resolved; field '" + f.name + "' skipped",
            filename, f.source_line, scope_name, f.name));
        return std::nullopt;
    }

    static std::vector<std::string> stripQualifiers(const std::vector<std::string>& toks)
    {
        std::vector<std::string> out;
        for (const auto& t : toks)
        {
            if (t == "const" || t == "volatile" || t == "mutable") continue;
            out.push_back(t);
        }
        return out;
    }

    static TypeInfo applyArrayDims(TypeInfo base, const std::vector<std::size_t>& dims)
    {
        TypeInfo r = base;
        for (std::size_t d : dims)
            r.size *= (d == 0 ? 1 : d);
        return r;
    }

    std::optional<StdlibTypeEntry> tryStdlib(const std::string& combined) const
    {
        // Try the full string as-is first (handles `std :: vector` joined form).
        if (auto e = core::lookupStdlibType(combined, platform_, stdlib_impl_))
            return e;
        // Also try without `std ::` prefix (in case the joining gave us a bare name).
        constexpr std::string_view prefix = "std :: ";
        if (combined.size() > prefix.size() && combined.substr(0, prefix.size()) == prefix)
        {
            std::string bare = combined.substr(prefix.size());
            if (auto e = core::lookupStdlibType(bare, platform_, stdlib_impl_))
                return e;
        }
        return std::nullopt;
    }

    TargetPlatform                                          platform_;
    core::StdlibImpl                                        stdlib_impl_;
    const std::map<std::string, PrimitiveType>&             typedefs_;
    const std::map<std::string, core::ConfigTypeEntry>&     registry_;
    const CascadeLookup&                                    cascade_;
    std::map<std::size_t, Annotation>                       annotations_by_field_line_;
};

} // namespace core::parser
