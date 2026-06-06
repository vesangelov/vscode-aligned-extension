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

inline int scopeDepth(const std::vector<ScopeInfo>& scopes, int idx)
{
    int d = 0;
    while (idx >= 0 && static_cast<std::size_t>(idx) < scopes.size())
    {
        const int parent = scopes[static_cast<std::size_t>(idx)].parent_index;
        if (parent < 0)
            break;
        idx = parent;
        ++d;
    }
    return d;
}

// Build an EmittedLayout (JSON-shaped) from the StructLayout + resolved-field
// kinds. The two are aligned 1:1 by index.
inline core::EmittedLayout buildEmittedLayout(const StructLayout& layout,
                                              const ResolveResult& resolved)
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

        if (i < resolved.fields.size())
        {
            f.kind = resolutionKindToString(resolved.fields[i].kind);
            if (resolved.fields[i].source_line > 0)
                f.source_line = resolved.fields[i].source_line;
        }
        else
        {
            f.kind = "primitive";
        }

        out.fields.push_back(std::move(f));
    }
    return out;
}

} // namespace detail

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

    // Process scopes in deepest-first order so nested types are cached before
    // their parents reference them via in-file cascade.
    std::vector<int> order;
    order.reserve(scopes.scopes.size());
    for (int i = 0; i < static_cast<int>(scopes.scopes.size()); ++i)
        order.push_back(i);
    std::sort(order.begin(),
              order.end(),
              [&](int a, int b)
              {
                  const int da = detail::scopeDepth(scopes.scopes, a);
                  const int db = detail::scopeDepth(scopes.scopes, b);
                  if (da != db)
                      return da > db;
                  return a < b;
              });

    std::vector<core::StructAnalysis> analyses(scopes.scopes.size());

    for (int idx : order)
    {
        const ScopeInfo& scope = scopes.scopes[static_cast<std::size_t>(idx)];

        // Stage 3 — field classification.
        FieldsResult fields = classifyFields(lex.clean_source, scope, filename, result);

        // Stage 4 — type resolution.
        TypeResolver resolver(config.platform,
                              config.stdlib_impl,
                              scopes.typedefs,
                              config.types,
                              lex.annotations,
                              cascade);
        ResolveResult resolved = resolver.resolveAll(fields, scope.name, filename, result);

        // ─── Union handling (ADR-0012 v1.x) ──────────────────────────────────
        // All members share offset 0; no field ordering to change.
        // Report correct size/alignment; optimized/bytes_saved stay null.
        if (scope.kind == ScopeInfo::Kind::Union)
        {
            std::vector<FieldInfo> fi_list;
            fi_list.reserve(resolved.fields.size());
            for (const auto& rf : resolved.fields)
                fi_list.push_back(rf.info);

            const StructLayout layout = computeUnionLayout(scope.name, fi_list);

            core::StructAnalysis sa;
            sa.name = scope.name;
            if (!scope.qualified_name.empty() && scope.qualified_name != scope.name)
                sa.qualified_name = scope.qualified_name;
            sa.kind = "union";
            sa.source_location.file = filename;
            sa.source_location.line = scope.source_line;
            sa.source_location.column = 0;
            sa.original = detail::buildEmittedLayout(layout, resolved);

            analyses[static_cast<std::size_t>(idx)] = std::move(sa);

            cascade.put(scope.name, layout.total_size, layout.total_alignment);
            if (!scope.qualified_name.empty() && scope.qualified_name != scope.name)
                cascade.put(scope.qualified_name, layout.total_size, layout.total_alignment);
            continue;
        }

        // ─── Bitfield handling (ADR-0012 v1.x) ───────────────────────────────
        // Total size is modeled using System V bitfield packing rules.
        // Per-field layout and optimization are suppressed.
        if (fields.has_bitfield)
        {
            // Merge regular resolved fields and raw bitfield ParsedFields into a
            // single declaration-order list for the layout engine.
            std::vector<BitfieldEntry> bf_entries;
            bf_entries.reserve(resolved.fields.size() + fields.bitfields.size());

            for (const auto& rf : resolved.fields)
            {
                BitfieldEntry e;
                e.is_bitfield = false;
                e.name = rf.info.name;
                e.type = rf.info.type;
                e.field_size = rf.info.type_info.size;
                e.field_align = rf.info.type_info.alignment;
                e.original_index = rf.info.original_index;
                bf_entries.push_back(std::move(e));
            }

            for (const auto& pf : fields.bitfields)
            {
                BitfieldEntry e;
                e.is_bitfield = true;
                e.bf_width = pf.bitfield_width;
                e.original_index = pf.original_index;
                // Resolve the bitfield's storage-unit size from its declared type.
                // Bitfield types are always integer primitives; fall back to int.
                const auto prim = detail::recognizePrimitiveType(pf.base_type_tokens);
                const TypeInfo ti = getTypeInfo(prim.value_or(PrimitiveType::INT), config.platform);
                e.unit_size = ti.size;
                e.unit_align = ti.alignment;
                bf_entries.push_back(std::move(e));
            }

            // Sort by declaration order so the layout algorithm sees fields in the
            // order the compiler would.
            std::sort(bf_entries.begin(),
                      bf_entries.end(),
                      [](const BitfieldEntry& a, const BitfieldEntry& b)
                      { return a.original_index < b.original_index; });

            const StructLayout layout = computeBitfieldLayout(scope.name, bf_entries);

            core::StructAnalysis sa;
            sa.name = scope.name;
            if (!scope.qualified_name.empty() && scope.qualified_name != scope.name)
                sa.qualified_name = scope.qualified_name;
            sa.kind = detail::scopeKindToString(scope.kind);
            sa.source_location.file = filename;
            sa.source_location.line = scope.source_line;
            sa.source_location.column = 0;
            sa.original = detail::buildEmittedLayout(layout, resolved);

            analyses[static_cast<std::size_t>(idx)] = std::move(sa);
            cascade.put(scope.name, layout.total_size, layout.total_alignment);
            if (!scope.qualified_name.empty() && scope.qualified_name != scope.name)
                cascade.put(scope.qualified_name, layout.total_size, layout.total_alignment);
            continue;
        }

        // ─── Inheritance modelling (ADR-0012 §"Inheritance") ──────────────
        // v1.x scope:
        //   * single non-virtual base, derived NOT polymorphic, base resolvable
        //     via in-file cascade   → MODEL: prepend a pinned `__base` field.
        //   * single non-virtual base, base NOT resolvable
        //                            → warn INHERITANCE_UNRESOLVABLE, exclude.
        //   * multiple / virtual inheritance, OR derived polymorphic with base
        //                            → warn INHERITANCE_UNSUPPORTED, exclude.
        bool base_modeled = false;
        bool inheritance_unsupported = false;
        bool inheritance_unresolvable = false;
        if (scope.has_inheritance)
        {
            const bool is_single_non_virtual =
                (scope.bases.size() == 1) && !scope.bases[0].is_virtual;
            const bool combo_with_polymorphism = fields.is_polymorphic;
            if (!is_single_non_virtual || combo_with_polymorphism)
            {
                inheritance_unsupported = true;
            }
            else
            {
                if (auto base = cascade.find(scope.bases[0].name); base.has_value())
                {
                    FieldInfo bf;
                    bf.name = "__base";
                    bf.type = PrimitiveType::CUSTOM_TYPE;
                    bf.type_info = { base->first, base->second };
                    bf.original_index = 0;
                    bf.is_pinned = true;

                    ResolvedField base_rf;
                    base_rf.info = bf;
                    base_rf.kind = ResolutionKind::Base;
                    base_rf.source_line = scope.source_line;

                    for (auto& rf : resolved.fields)
                        rf.info.original_index += 1;
                    resolved.fields.insert(resolved.fields.begin(), std::move(base_rf));
                    base_modeled = true;
                }
                else
                {
                    inheritance_unresolvable = true;
                }
            }
        }

        // For polymorphic structs (any virtual method ⇒ compiler injects a
        // vtable pointer at offset 0; ADR-0012 §"Virtual methods"). We
        // synthesise that pointer as a normal FieldInfo so the layout
        // engine accounts for its 4/8 bytes and the optimizer keeps it
        // pinned at position 0. Real fields keep their declaration order
        // but their original_index shifts by 1.
        if (fields.is_polymorphic)
        {
            FieldInfo vptr;
            vptr.name = "__vtable_ptr";
            vptr.type = PrimitiveType::POINTER;
            vptr.type_info = getTypeInfo(PrimitiveType::POINTER, config.platform);
            vptr.original_index = 0;
            vptr.is_pinned = true;

            ResolvedField vptr_rf;
            vptr_rf.info = vptr;
            vptr_rf.kind = ResolutionKind::Vtable;
            vptr_rf.source_line = scope.source_line;

            for (auto& rf : resolved.fields)
                rf.info.original_index += 1;
            resolved.fields.insert(resolved.fields.begin(), std::move(vptr_rf));
        }

        // Build FieldInfo list for the layout engine.
        std::vector<FieldInfo> fi_list;
        fi_list.reserve(resolved.fields.size());
        for (const auto& rf : resolved.fields)
            fi_list.push_back(rf.info);

        // Compute the original layout — use packed variant when applicable.
        const std::size_t pack_n_val =
            scope.is_attribute_packed ? 1 : (scope.is_pragma_packed ? scope.pack_n : 0);
        const StructLayout layout = (pack_n_val > 0)
                                        ? computePackedLayout(scope.name, fi_list, pack_n_val)
                                        : computeLayout(scope.name, fi_list);

        // Emit the inheritance diagnostics now that we know which bucket
        // this struct fell into.
        if (inheritance_unsupported)
        {
            std::string msg = "Struct '" + scope.name + "' uses ";
            if (scope.bases.size() > 1)
                msg += "multiple inheritance";
            else if (!scope.bases.empty() && scope.bases[0].is_virtual)
                msg += "virtual inheritance";
            else
                msg += "polymorphism combined with inheritance";
            msg += " — layout not modeled (ADR-0012 v2.0)";
            core::Diagnostic d;
            d.code = std::string(core::diag::INHERITANCE_UNSUPPORTED);
            d.severity = core::Severity::Warning;
            d.message = std::move(msg);
            d.location.file = filename;
            d.location.line = scope.source_line;
            d.struct_name = scope.name;
            result.warnings.push_back(std::move(d));
        }
        else if (inheritance_unresolvable && !scope.bases.empty())
        {
            core::Diagnostic d;
            d.code = std::string(core::diag::INHERITANCE_UNRESOLVABLE);
            d.severity = core::Severity::Warning;
            d.message = "Base class '" + scope.bases[0].name + "' of '" + scope.name +
                        "' not found in the in-file cascade; layout not modeled";
            d.location.file = filename;
            d.location.line = scope.source_line;
            d.struct_name = scope.name;
            result.warnings.push_back(std::move(d));
        }

        // Decide whether to compute the optimized layout. Per ADR-0010 /
        // ADR-0012, several conditions exclude a struct from optimization.
        // `is_polymorphic` USED to be in this list; v1.x now models the
        // vtable pointer so polymorphic structs are optimizable again.
        // Inheritance is now optimizable too — but only when we successfully
        // modeled the base; unresolvable/unsupported cases stay excluded.
        const bool inheritance_blocks = scope.has_inheritance && !base_modeled;
        const bool is_packed = scope.is_pragma_packed || scope.is_attribute_packed;
        const bool exclude_optimization = fields.has_bitfield || resolved.has_unknown_type ||
                                          inheritance_blocks || is_packed ||
                                          scope.has_preprocessor_in_body;

        // Packed structs: report correct layout but never suggest reordering
        // (packing is intentional — reordering would break wire format / ABI).
        if (is_packed)
        {
            core::Diagnostic d;
            d.code = std::string(core::diag::STRUCT_PACKING_ENFORCED);
            d.severity = core::Severity::Info;
            d.message = "Struct '" + scope.name +
                        "' is packed; reordering suppressed to preserve memory layout";
            d.location.file = filename;
            d.location.line = scope.source_line;
            d.struct_name = scope.name;
            result.warnings.push_back(std::move(d));
        }

        // Assemble StructAnalysis.
        core::StructAnalysis sa;
        sa.name = scope.name;
        if (!scope.qualified_name.empty() && scope.qualified_name != scope.name)
            sa.qualified_name = scope.qualified_name;
        sa.kind = detail::scopeKindToString(scope.kind);
        sa.source_location.file = filename;
        sa.source_location.line = scope.source_line;
        sa.source_location.column = 0;
        sa.original = detail::buildEmittedLayout(layout, resolved);

        if (!exclude_optimization && !resolved.fields.empty())
        {
            OptimizationResult opt = optimizeLayout(scope.name, fi_list, config.platform);
            const double padding_pct = sa.original.padding_percentage;

            if (opt.bytes_saved > 0 && padding_pct >= config.output.padding_percentage_threshold)
            {
                // Build emitted optimized layout. Reuse resolved kinds in the
                // optimized order via original_index lookup.
                ResolveResult resolved_opt;
                resolved_opt.fields.reserve(opt.optimized_fields.size());
                for (const auto& f : opt.optimized_fields)
                {
                    // Find matching resolved field by original_index.
                    ResolvedField rf;
                    rf.info = f;
                    rf.kind = ResolutionKind::Primitive;
                    for (const auto& orig : resolved.fields)
                    {
                        if (orig.info.original_index == f.original_index)
                        {
                            rf.kind = orig.kind;
                            rf.source_line = orig.source_line;
                            break;
                        }
                    }
                    resolved_opt.fields.push_back(rf);
                }
                sa.optimized = detail::buildEmittedLayout(opt.optimized, resolved_opt);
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

        analyses[static_cast<std::size_t>(idx)] = std::move(sa);

        // Cache for in-file cascade. Use both simple and qualified names so
        // downstream fields can match by whichever spelling they used.
        cascade.put(scope.name, layout.total_size, layout.total_alignment);
        if (!scope.qualified_name.empty() && scope.qualified_name != scope.name)
            cascade.put(scope.qualified_name, layout.total_size, layout.total_alignment);
    }

    // Emit scopes in source (Stage 2) order — preserves diff-friendly tests.
    for (auto& sa : analyses)
    {
        if (!sa.name.empty())
            result.structs.push_back(std::move(sa));
    }

    return result;
}

} // namespace core::parser
