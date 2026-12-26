#pragma once

#include "core/analysis_result.hpp"
#include "core/config.hpp"
#include "core/layout_engine.hpp"
#include "core/optimizer.hpp"
#include "core/types.hpp"

#include "parser/field_stage.hpp"
#include "parser/lex_stage.hpp"
#include "parser/resolve_stage.hpp"
#include "parser/scope_stage.hpp"

#include <algorithm>
#include <cstddef>
#include <ctime>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Pipeline orchestrator — runs all parser stages and the optimizer to build
// a complete core::AnalysisResult (ADR-0003 shape) ready for the reporter.
//
//   source ──► Stage 1 (lex)    ──► clean_source + annotations
//          ──► Stage 2 (scope)  ──► scopes + typedefs
//   per scope (deepest first for cascade):
//          ──► Stage 3 (field)  ──► ParsedFields
//          ──► Stage 4 (resolve)──► ResolvedFields (FieldInfo + kind)
//          ──► computeLayout    ──► StructLayout
//          ──► optimizeLayout   ──► OptimizationResult  (when permitted)
//          ──► StructAnalysis   ──► added to result.structs

namespace core::parser
{

namespace detail
{

// Gives a vtable pointer that was laid out `gap` bytes too wide its real size
// back and reports the difference as padding.
inline void vtableGapToPadding(StructLayout& layout, std::size_t gap)
{
    if (gap == 0 || layout.fields.empty())
        return;
    layout.fields[0].size -= gap;
    layout.useful_data_size -= gap;
    layout.total_padding += gap;
    if (layout.fields.size() > 1)
        layout.fields[1].padding_before += gap;
    else
        layout.trailing_padding += gap;
}

inline std::string isoTimestampNow()
{
    const std::time_t t = std::time(nullptr);
    std::tm tm_buf{};
#if defined(_WIN32)
    gmtime_s(&tm_buf, &t);
#else
    gmtime_r(&t, &tm_buf);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm_buf);
    return std::string(buf);
}

inline std::string scopeKindToString(ScopeInfo::Kind k)
{
    switch (k)
    {
    case ScopeInfo::Kind::Struct:
        return "struct";
    case ScopeInfo::Kind::Class:
        return "class";
    case ScopeInfo::Kind::Union:
        return "union";
    }
    return "struct";
}

inline std::string resolutionKindToString(ResolutionKind k)
{
    switch (k)
    {
    case ResolutionKind::Primitive:
        return "primitive";
    case ResolutionKind::Pointer:
        return "pointer";
    case ResolutionKind::Array:
        return "array";
    case ResolutionKind::Bitfield:
        return "bitfield";
    case ResolutionKind::CustomAnnotated:
        return "custom-annotated";
    case ResolutionKind::CustomStdlib:
        return "custom-stdlib";
    case ResolutionKind::CustomCascade:
        return "custom-cascade";
    case ResolutionKind::CustomRegistry:
        return "custom-registry";
    case ResolutionKind::Vtable:
        return "vtable";
    case ResolutionKind::Base:
        return "base";
    }
    return "primitive";
}

// Build an EmittedLayout (JSON-shaped) from the StructLayout + resolved-field
// kinds, matched by original_index.
inline core::EmittedLayout buildEmittedLayout(const StructLayout& layout,
                                              const std::vector<ResolvedField>& resolved)
{
    core::EmittedLayout out;
    out.total_size = layout.total_size;
    out.total_alignment = layout.total_alignment;
    out.total_padding = layout.total_padding;
    out.useful_data_size = layout.useful_data_size;
    out.trailing_padding = layout.trailing_padding;
    out.padding_percentage = (layout.total_size > 0)
                                 ? (100.0 * static_cast<double>(layout.total_padding) /
                                    static_cast<double>(layout.total_size))
                                 : 0.0;

    for (std::size_t i = 0; i < layout.fields.size(); ++i)
    {
        const auto& fl = layout.fields[i];

        core::EmittedFieldLayout f;
        f.name = fl.name;
        f.type = std::string(toString(fl.type));
        f.size = fl.size;
        f.alignment = fl.alignment;
        f.offset = fl.offset;
        f.padding_before = fl.padding_before;
        f.original_index = fl.original_index;

        f.kind = "primitive";
        for (const auto& rf : resolved)
        {
            if (rf.info.original_index != fl.original_index)
                continue;
            f.kind = resolutionKindToString(rf.kind);
            if (!rf.type_name.empty())
                f.type = rf.type_name;
            if (rf.source_line > 0)
                f.source_line = rf.source_line;
            if (rf.source_end_line > 0)
                f.source_end_line = rf.source_end_line;
            break;
        }

        out.fields.push_back(std::move(f));
    }
    return out;
}

inline bool isCSource(const std::string& filename)
{
    return filename.size() > 2 && filename.compare(filename.size() - 2, 2, ".c") == 0;
}

// A synthetic member the compiler adds in front of the declared ones.
inline ResolvedField makePinnedField(std::string name,
                                     std::string type_name,
                                     PrimitiveType type,
                                     TypeInfo ti,
                                     ResolutionKind kind,
                                     std::size_t line)
{
    ResolvedField rf;
    rf.info.name = std::move(name);
    rf.info.type = type;
    rf.info.type_info = ti;
    rf.info.is_pinned = true;
    rf.kind = kind;
    rf.type_name = std::move(type_name);
    rf.source_line = line;
    return rf;
}

// A bitfield whose declared type and width are both known.
struct SizedBitfield
{
    std::string name;
    std::size_t width = 0;
    TypeInfo unit{};
    std::size_t original_index = 0;
};

// Skips bitfields that can't be sized; the result is then shorter than the input.
template <typename Bitfields>
std::vector<SizedBitfield> sizeBitfields(const Bitfields& bitfields, const TypeResolver& resolver)
{
    std::vector<SizedBitfield> out;
    out.reserve(bitfields.size());
    for (const auto& pf : bitfields)
    {
        const auto unit = resolver.resolveBitfieldType(pf.base_type_tokens);
        if (!unit)
            continue;
        std::size_t width = pf.bitfield_width;
        if (!pf.bitfield_width_expr.empty())
        {
            const auto value = resolver.evaluateSize(pf.bitfield_width_expr);
            if (!value)
                continue;
            width = *value;
        }
        out.push_back({ pf.name, width, *unit, pf.original_index });
    }
    return out;
}

// Name, kind and position of a struct; no layout yet.
inline core::StructAnalysis describeScope(const ScopeInfo& scope,
                                          const std::string& clean_source,
                                          const std::string& filename)
{
    core::StructAnalysis sa;
    sa.name = scope.name;
    if (!scope.qualified_name.empty() && scope.qualified_name != scope.name)
        sa.qualified_name = scope.qualified_name;
    sa.kind = detail::scopeKindToString(scope.kind);
    sa.source_location.file = filename;
    sa.source_location.line = scope.source_line;
    sa.source_location.column = 0;
    sa.source_end_line = 1 + static_cast<std::size_t>(std::count(
                                 clean_source.begin(),
                                 clean_source.begin() + static_cast<std::ptrdiff_t>(scope.body_end),
                                 '\n'));
    return sa;
}

// Records the better order, if it is worth suggesting.
inline void addSuggestion(core::StructAnalysis& sa,
                          const OptimizationResult& opt,
                          const std::vector<ResolvedField>& resolved,
                          double threshold)
{
    if (opt.bytes_saved > 0 && sa.original.padding_percentage >= threshold)
    {
        sa.optimized = buildEmittedLayout(opt.optimized, resolved);
        sa.bytes_saved = opt.bytes_saved;

        std::vector<std::string> order_names;
        order_names.reserve(opt.optimized_fields.size());
        for (const auto& f : opt.optimized_fields)
            order_names.push_back(f.name);
        sa.suggested_order = std::move(order_names);
    }
    else
    {
        sa.is_already_optimal = (opt.bytes_saved == 0);
    }
}

} // namespace detail

// Stages 3-6 for one struct. The result has no name when there is nothing to
// report: an unterminated body or an unnamed member struct.
inline core::StructAnalysis analyzeScope(const ScopeInfo& scope,
                                         const LexResult& lex,
                                         const ScopeResult& scopes,
                                         const std::string& filename,
                                         const core::Config& config,
                                         CascadeLookup& cascade,
                                         core::AnalysisResult& result)
{
    const bool is_c = detail::isCSource(filename);
    const bool msvc_abi = config.platform == TargetPlatform::X86_64_WINDOWS;

    if (scope.body_end <= scope.body_start)
        return {}; // unterminated body — the user is still typing

    const auto warn = [&](std::string_view code, core::Severity severity, std::string message)
    {
        core::Diagnostic d;
        d.code = std::string(code);
        d.severity = severity;
        d.message = std::move(message);
        d.location.file = filename;
        d.location.line = scope.source_line;
        d.struct_name = scope.name;
        result.warnings.push_back(std::move(d));
    };

    // Stage 3 — field classification.
    FieldsResult fields = classifyFields(lex.clean_source, scope, filename, result);

    // Stage 4 — type resolution. Unqualified names are looked up from the
    // struct outwards; an unnamed struct starts at its nearest named parent.
    std::string scope_path = scope.qualified_name;
    for (int p = scope.parent_index; scope_path.empty() && p >= 0;
         p = scopes.scopes[static_cast<std::size_t>(p)].parent_index)
        scope_path = scopes.scopes[static_cast<std::size_t>(p)].qualified_name;

    TypeResolver resolver(config.platform,
                          config.stdlib_impl,
                          scopes.typedefs,
                          config.types,
                          lex.annotations,
                          cascade);
    resolver.setContext(scopes, scope_path);
    ResolveResult resolved =
        resolver.resolveAll(fields, scope.name, filename, result, scope.source_line);

    const auto struct_align = resolver.evaluateAlignment(scope.align_exprs);
    std::size_t min_align = struct_align.value_or(1);
    const std::size_t pack_n =
        scope.is_attribute_packed ? 1 : (scope.is_pragma_packed ? scope.pack_n : 0);

    const auto bitfields = detail::sizeBitfields(fields.bitfields, resolver);

    // Reasons why the computed size can't be trusted.
    bool partial = bitfields.size() != fields.bitfields.size() || resolved.has_unknown_type ||
                   fields.has_unmodeled_field || scope.has_preprocessor_in_body ||
                   !struct_align.has_value();
    bool non_pod = fields.is_non_pod || scope.has_inheritance;
    for (const auto& rf : resolved.fields)
        non_pod = non_pod || rf.is_non_pod;

    // ─── Synthetic leading members ───────────────────────────────────────
    // Itanium and Microsoft ABIs agree on the cases modeled here: a class
    // that introduces the first virtual function gets a vtable pointer at
    // offset 0, followed by the base subobject. If the base is already
    // polymorphic, its vtable pointer is reused.
    std::vector<ResolvedField> pinned;
    bool polymorphic = fields.is_polymorphic;
    bool inheritance_blocks = false;
    std::size_t empty_base_align = 1;
    if (scope.has_inheritance)
    {
        const bool single = scope.bases.size() == 1 && !scope.bases[0].is_virtual;
        const CascadeEntry* base = nullptr;
        if (single)
        {
            std::string prefix = scope_path;
            while (base == nullptr && !prefix.empty())
            {
                const std::size_t cut = prefix.rfind("::");
                prefix = cut == std::string::npos ? std::string{} : prefix.substr(0, cut);
                base = cascade.findEntry(prefix.empty() ? scope.bases[0].name
                                                        : prefix + "::" + scope.bases[0].name);
            }
        }
        if (!single)
        {
            inheritance_blocks = true;
            warn(core::diag::INHERITANCE_UNSUPPORTED,
                 core::Severity::Warning,
                 "Struct '" + scope.name + "' uses " +
                     (scope.bases.size() > 1 ? "multiple" : "virtual") +
                     " inheritance — layout not modeled (ADR-0012 v2.0)");
        }
        else if (base == nullptr || !base->is_known)
        {
            inheritance_blocks = true;
            warn(core::diag::INHERITANCE_UNRESOLVABLE,
                 core::Severity::Warning,
                 "Base class '" + scope.bases[0].name + "' of '" + scope.name +
                     (base == nullptr ? "' not found in the in-file cascade; layout not modeled"
                                      : "' has an incomplete layout; layout not modeled"));
        }
        else
        {
            // An empty base takes no room and shares offset 0, but its
            // alignment still counts.
            const bool empty_base = base->size_as_base == 0;
            if (empty_base)
            {
                empty_base_align = base->alignment;
                min_align = std::max(min_align, base->alignment);
            }
            pinned.push_back(
                detail::makePinnedField("__base",
                                        scope.bases[0].name,
                                        PrimitiveType::CUSTOM_TYPE,
                                        { base->size_as_base, empty_base ? 1 : base->alignment },
                                        ResolutionKind::Base,
                                        scope.source_line));
        }
        if (base != nullptr && base->is_polymorphic)
            polymorphic = false; // vtable pointer lives in the base
    }
    if (polymorphic && scope.kind != ScopeInfo::Kind::Union)
    {
        pinned.insert(pinned.begin(),
                      detail::makePinnedField("__vtable_ptr",
                                              "void*",
                                              PrimitiveType::POINTER,
                                              getTypeInfo(PrimitiveType::POINTER, config.platform),
                                              ResolutionKind::Vtable,
                                              scope.source_line));
    }
    partial = partial || inheritance_blocks;

    for (auto& rf : resolved.fields)
        rf.info.original_index += pinned.size();
    for (std::size_t i = 0; i < pinned.size(); ++i)
        pinned[i].info.original_index = i;
    const std::size_t synthetic = pinned.size();
    resolved.fields.insert(resolved.fields.begin(), pinned.begin(), pinned.end());

    std::vector<FieldInfo> fi_list;
    fi_list.reserve(resolved.fields.size());
    for (const auto& rf : resolved.fields)
        fi_list.push_back(rf.info);

    // Microsoft: a newly introduced vtable pointer pushes everything after it
    // back by the strictest member or base alignment (alignas() on the class itself
    // does not count), not just by 8 bytes. Laid out as a wider pointer; the
    // surplus is turned into padding afterwards.
    std::size_t vtable_gap = 0;
    if (msvc_abi && !pinned.empty() && pinned[0].kind == ResolutionKind::Vtable)
    {
        std::size_t class_align = empty_base_align;
        if (pack_n == 0)
            for (const auto& fi : fi_list)
                class_align = std::max(class_align, fi.type_info.alignment);
        std::size_t& vtable_size = fi_list[0].type_info.size;
        if (class_align > vtable_size)
        {
            vtable_gap = class_align - vtable_size;
            vtable_size = class_align;
        }
    }

    // ─── Layout ──────────────────────────────────────────────────────────
    StructLayout layout;
    if (scope.kind == ScopeInfo::Kind::Union)
    {
        // A bitfield member occupies its bytes from offset 0.
        for (const auto& bf : bitfields)
            fi_list.push_back({ bf.name,
                                PrimitiveType::CUSTOM_TYPE,
                                { msvc_abi ? bf.unit.size : (bf.width + 7) / 8, bf.unit.alignment },
                                bf.original_index });
        layout = computeUnionLayout(scope.name, fi_list, pack_n, min_align);
    }
    else if (fields.has_bitfield)
    {
        // Merge regular fields and bitfields back into declaration order.
        std::vector<BitfieldEntry> entries;
        entries.reserve(fi_list.size() + fields.bitfields.size());
        for (const auto& fi : fi_list)
        {
            BitfieldEntry e;
            e.name = fi.name;
            e.type = fi.type;
            e.field_size = fi.type_info.size;
            e.field_align = fi.type_info.alignment;
            e.original_index = fi.original_index;
            entries.push_back(std::move(e));
        }
        for (const auto& bf : bitfields)
        {
            if (bf.width > bf.unit.size * 8)
            {
                partial = true;
                continue;
            }
            BitfieldEntry e;
            e.is_bitfield = true;
            e.is_unnamed = bf.name.empty();
            e.bf_width = bf.width;
            e.unit_size = bf.unit.size;
            e.unit_align = bf.unit.alignment;
            e.original_index = bf.original_index + synthetic;
            entries.push_back(std::move(e));
        }
        std::sort(entries.begin(),
                  entries.end(),
                  [](const BitfieldEntry& a, const BitfieldEntry& b)
                  { return a.original_index < b.original_index; });
        layout = computeBitfieldLayout(scope.name, entries, msvc_abi, pack_n, min_align);
    }
    else if (pack_n > 0)
        layout = computePackedLayout(scope.name, fi_list, pack_n, min_align);
    else
        layout = computeLayout(scope.name, fi_list, min_align);
    detail::vtableGapToPadding(layout, vtable_gap);

    // C++ guarantees distinct objects distinct addresses; GNU C does not.
    const bool is_empty = layout.total_size == 0 && !partial;
    if (is_empty && !is_c)
        layout.total_size = layout.total_alignment;

    // Packed structs: report correct layout but never suggest reordering
    // (packing is intentional — reordering would break wire format / ABI).
    const bool is_packed = scope.is_pragma_packed || scope.is_attribute_packed;
    if (is_packed && !scope.is_anonymous)
        warn(core::diag::STRUCT_PACKING_ENFORCED,
             core::Severity::Info,
             "Struct '" + scope.name +
                 "' is packed; reordering suppressed to preserve memory layout");

    // ─── Remember it for structs that embed or derive from this one ──────
    CascadeEntry entry;
    entry.size = layout.total_size;
    entry.alignment = layout.total_alignment;
    entry.is_known = !partial;
    entry.is_polymorphic = !partial && (fields.is_polymorphic ||
                                        (scope.has_inheritance &&
                                         [&]
                                         {
                                             const auto* b = cascade.findEntry(scope.bases[0].name);
                                             return b != nullptr && b->is_polymorphic;
                                         }()));
    entry.is_non_pod = non_pod;
    entry.size_as_base = is_empty  ? 0
                         : non_pod ? layout.total_size - layout.trailing_padding
                                   : layout.total_size;
    if (msvc_abi && !is_empty)
    {
        // Microsoft never reuses tail padding, except the part that only
        // exists because of alignas() on the class.
        std::size_t natural = empty_base_align;
        for (const auto& fi : fi_list)
            natural = std::max(natural, fi.type_info.alignment);
        for (const auto& bf : bitfields)
            natural = std::max(natural, bf.unit.alignment);
        const std::size_t end = layout.total_size - layout.trailing_padding;
        entry.size_as_base = std::min(layout.total_size, (end + natural - 1) / natural * natural);
    }

    if (scope.is_anonymous)
    {
        cascade.put(anonymousTypeKey(scope.body_start), entry);
        return {}; // reported as a member of its parent, not on its own
    }
    cascade.put(scope.name, entry);
    if (!scope.qualified_name.empty() && scope.qualified_name != scope.name)
        cascade.put(scope.qualified_name, entry);

    // ─── Assemble StructAnalysis ─────────────────────────────────────────
    core::StructAnalysis sa = detail::describeScope(scope, lex.clean_source, filename);
    sa.is_partial = partial;
    sa.original = detail::buildEmittedLayout(layout, resolved.fields);

    // Bitfields, unions and packed structs are laid out the way they are on
    // purpose; a partial layout can't be reasoned about (ADR-0010/0012).
    const bool can_optimize = !partial && !is_packed && !fields.has_bitfield &&
                              scope.kind != ScopeInfo::Kind::Union && !resolved.fields.empty();
    if (can_optimize)
    {
        OptimizationResult opt = optimizeLayout(scope.name, fi_list, config.platform, min_align);
        detail::vtableGapToPadding(opt.optimized, vtable_gap);
        detail::addSuggestion(sa, opt, resolved.fields, config.output.padding_percentage_threshold);
    }

    return sa;
}

inline core::AnalysisResult analyzeSource(std::string_view source,
                                          const std::string& filename,
                                          const core::Config& config)
{
    core::AnalysisResult result;
    result.platform = std::string(toString(config.platform));
    result.input.file = filename;
    result.input.analyzed_at = detail::isoTimestampNow();
    result.generator.variant =
        (config.variant == core::Variant::Lightweight) ? "lightweight" : "libclang";

    // Stage 1 — lexical preprocessing.
    LexResult lex = lexicalPreprocess(source, filename, result);
    if (!result.errors.empty())
        return result; // PARSE_ERROR / unterminated literal — bail out cleanly.

    // Stage 2 — scope discovery.
    ScopeResult scopes = discoverScopes(lex.clean_source, filename, result);

    if (scopes.scopes.empty())
        return result; // No structs to analyze; warnings/errors already on result.

    // Cascade cache (populated as scopes resolve).
    CascadeLookup cascade;

    // Process scopes in the order their bodies END: nested types come before
    // the struct containing them, and earlier siblings before later ones — so
    // every by-value member type has been laid out when it is needed.
    std::vector<std::size_t> order(scopes.scopes.size());
    std::iota(order.begin(), order.end(), std::size_t{ 0 });
    std::sort(order.begin(),
              order.end(),
              [&](std::size_t a, std::size_t b)
              { return scopes.scopes[a].body_end < scopes.scopes[b].body_end; });

    std::vector<core::StructAnalysis> analyses(scopes.scopes.size());

    for (const std::size_t idx : order)
        analyses[idx] =
            analyzeScope(scopes.scopes[idx], lex, scopes, filename, config, cascade, result);

    // Emit scopes in source (Stage 2) order — preserves diff-friendly tests.
    for (auto& sa : analyses)
    {
        if (!sa.name.empty())
            result.structs.push_back(std::move(sa));
    }

    return result;
}

} // namespace core::parser
