#pragma once

#include "core/analysis_result.hpp"
#include "core/config.hpp"
#include "core/diagnostic.hpp"
#include "core/layout_engine.hpp"
#include "core/stdlib_types.hpp"
#include "core/types.hpp"

#include "parser/const_expr.hpp"
#include "parser/field_stage.hpp"
#include "parser/lex_stage.hpp"
#include "parser/scope_stage.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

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
    CustomRegistry,

    // Synthetic vtable pointer of a polymorphic struct (ADR-0012). Carries
    // pointer size + alignment for the target platform; pinned at offset 0
    // because the C++ ABI guarantees that placement.
    Vtable,

    // Synthetic base-class subobject of a derived struct (ADR-0012 single
    // non-virtual inheritance). Size + alignment come from the in-file
    // cascade lookup of the base's earlier-analyzed layout. Pinned so the
    // optimizer keeps it at offset 0, matching the C++ ABI.
    Base
};

struct ResolvedField
{
    FieldInfo info; // name + PrimitiveType + TypeInfo + original_index
    ResolutionKind kind;
    std::size_t source_line = 0;
    std::size_t source_end_line = 0;
    std::string type_name;   // as written in the source, for display
    bool is_non_pod = false; // see FieldsResult::is_non_pod
};

struct ResolveResult
{
    std::vector<ResolvedField> fields;

    // Flags relayed from parsing + resolution
    bool has_bitfield = false;
    bool is_polymorphic = false;
    bool has_unknown_type = false;
    bool has_unknown_bitfield = false;
    bool stdlib_used = false; // → STDLIB_HEURISTIC warning emitted
    bool annotation_used = false;
    bool registry_used = false;
    bool cascade_used = false;
};

// Helper accessible to the resolver: lookup the layout (size + alignment) of
// an in-file scope by simple or qualified name. The pipeline owns the cache.
struct CascadeEntry
{
    std::size_t size = 0;
    std::size_t alignment = 1;

    // Bytes the type occupies as a base class: an Itanium-ABI derived class may
    // reuse the tail padding of a non-POD base, and an empty base takes none.
    std::size_t size_as_base = 0;

    bool is_known = true; // false: found, but its layout is incomplete
    bool is_polymorphic = false;
    bool is_non_pod = false;
};

class CascadeLookup
{
public:
    void put(const std::string& name, std::size_t size, std::size_t alignment)
    {
        put(name, CascadeEntry{ size, alignment, size });
    }
    void put(const std::string& name, const CascadeEntry& entry)
    {
        entries_[name] = entry;
    }

    const CascadeEntry* findEntry(const std::string& name) const
    {
        auto it = entries_.find(name);
        return it == entries_.end() ? nullptr : &it->second;
    }

    std::optional<std::pair<std::size_t, std::size_t>> find(const std::string& name) const
    {
        const CascadeEntry* e = findEntry(name);
        if (e == nullptr || !e->is_known)
            return std::nullopt;
        return std::make_pair(e->size, e->alignment);
    }

private:
    std::unordered_map<std::string, CascadeEntry> entries_;
};

namespace detail
{

inline std::string joinTokens(const std::vector<std::string>& toks)
{
    std::string s;
    for (std::size_t i = 0; i < toks.size(); ++i)
    {
        if (i > 0)
            s += ' ';
        s += toks[i];
    }
    return s;
}

// "std", "::", "vector" → "std::vector"; words stay separated by a space.
inline std::string compactName(const std::vector<std::string>& toks)
{
    std::string s;
    for (const auto& t : toks)
    {
        if (!s.empty() && isIdCont(static_cast<unsigned char>(s.back())) &&
            isIdCont(static_cast<unsigned char>(t[0])))
            s += ' ';
        s += t;
    }
    return s;
}

inline core::Diagnostic makeDiag(std::string_view code,
                                 core::Severity sev,
                                 std::string msg,
                                 const std::string& filename,
                                 std::size_t line,
                                 std::optional<std::string> struct_name = {},
                                 std::optional<std::string> field_name = {})
{
    core::Diagnostic d;
    d.code = std::string(code);
    d.severity = sev;
    d.message = std::move(msg);
    d.location.file = filename;
    d.location.line = line;
    d.struct_name = std::move(struct_name);
    d.field_name = std::move(field_name);
    return d;
}

} // namespace detail

class TypeResolver
{
public:
    TypeResolver(TargetPlatform platform,
                 core::StdlibImpl stdlib_impl,
                 const std::map<std::string, PrimitiveType>& typedefs,
                 const std::map<std::string, core::ConfigTypeEntry>& registry,
                 const std::vector<Annotation>& annotations,
                 const CascadeLookup& cascade)
        : platform_(platform), stdlib_impl_(stdlib_impl), typedefs_(typedefs), registry_(registry),
          cascade_(cascade)
    {
        // Index annotations by the line they apply to (annotation_line + 1).
        for (const auto& a : annotations)
            annotations_by_field_line_[a.line + 1] = a;
    }

    // Supplies file-level names (aliases, constants) and the qualified name of
    // the struct being resolved, from which unqualified lookups start.
    void setContext(const ScopeResult& scopes, std::string scope_path)
    {
        scopes_ = &scopes;
        scope_path_ = std::move(scope_path);
    }

    // Evaluates an array bound / bitfield width / alignas argument.
    std::optional<std::size_t> evaluateSize(const std::vector<std::string>& expr,
                                            int depth = 0) const
    {
        const auto v = evaluate(expr, depth);
        if (!v || *v < 0)
            return std::nullopt;
        return static_cast<std::size_t>(*v);
    }

    // Largest alignment requested by a list of alignas()/aligned() arguments,
    // or nullopt when one of them can't be evaluated.
    std::optional<std::size_t> evaluateAlignment(
        const std::vector<std::vector<std::string>>& exprs) const
    {
        std::size_t result = 1;
        for (const auto& e : exprs)
        {
            std::optional<std::size_t> a = evaluateSize(e);
            if (!a) // alignas(Type)
                if (auto r = resolveTypeId(e, 0))
                    a = r->ti.alignment;
            if (!a || (*a & (*a - 1)) != 0)
                return std::nullopt;
            result = std::max(result, *a);
        }
        return result;
    }

    // Storage type of a bitfield (integer, enum or alias of one).
    std::optional<TypeInfo> resolveBitfieldType(const std::vector<std::string>& tokens) const
    {
        if (auto r = resolveTypeId(tokens, 0))
            return r->ti;
        return std::nullopt;
    }

    ResolveResult resolveAll(const FieldsResult& parsed,
                             const std::string& scope_name,
                             const std::string& filename,
                             core::AnalysisResult& diagnostics,
                             std::size_t struct_line = 0) const
    {
        ResolveResult result;
        result.has_bitfield = parsed.has_bitfield;
        result.is_polymorphic = parsed.is_polymorphic;

        for (const auto& f : parsed.fields)
        {
            // Use the ParsedField's own original_index so that regular fields in
            // a bitfield struct (which skip indices occupied by bitfields) carry
            // their true declaration position all the way to the emitted JSON.
            auto rf = resolveOne(f, scope_name, filename, diagnostics, f.original_index);
            if (rf.has_value())
            {
                result.fields.push_back(*rf);
                if (rf->kind == ResolutionKind::CustomStdlib)
                    result.stdlib_used = true;
                if (rf->kind == ResolutionKind::CustomAnnotated)
                    result.annotation_used = true;
                if (rf->kind == ResolutionKind::CustomRegistry)
                    result.registry_used = true;
                if (rf->kind == ResolutionKind::CustomCascade)
                    result.cascade_used = true;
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
                core::diag::STDLIB_HEURISTIC,
                core::Severity::Warning,
                "Struct '" + scope_name +
                    "' uses stdlib heuristic types; "
                    "size depends on stdlib implementation (libstdc++/libc++/MSVC).",
                filename,
                struct_line,
                scope_name));
        }
        if (result.annotation_used)
        {
            diagnostics.warnings.push_back(detail::makeDiag(
                core::diag::ANNOTATION_OVERRIDE_USED,
                core::Severity::Info,
                "Struct '" + scope_name + "' has fields with `@struct-align:` overrides",
                filename,
                struct_line,
                scope_name));
        }
        if (result.cascade_used)
        {
            diagnostics.warnings.push_back(detail::makeDiag(
                core::diag::IN_FILE_CASCADE_USED,
                core::Severity::Info,
                "Struct '" + scope_name + "' references in-file types resolved by cascade",
                filename,
                struct_line,
                scope_name));
        }
        if (result.registry_used)
        {
            diagnostics.warnings.push_back(
                detail::makeDiag(core::diag::REGISTRY_OVERRIDE_USED,
                                 core::Severity::Info,
                                 "Struct '" + scope_name + "' uses types from the config registry",
                                 filename,
                                 struct_line,
                                 scope_name));
        }

        return result;
    }

private:
    struct TypeResult
    {
        TypeInfo ti{ 0, 1 };
        PrimitiveType prim = PrimitiveType::CUSTOM_TYPE;
        ResolutionKind kind = ResolutionKind::Primitive;
        bool is_non_pod = false;
    };

    static constexpr int kMaxDepth = 24; // alias / template nesting guard

    std::optional<ResolvedField> resolveOne(const ParsedField& f,
                                            const std::string& scope_name,
                                            const std::string& filename,
                                            core::AnalysisResult& diags,
                                            std::size_t order_index) const
    {
        // Bitfield is handled upstream (Stage 3 marks struct, doesn't emit
        // bitfield fields). If somehow it slips through, skip.
        if (f.is_bitfield)
            return std::nullopt;

        ResolvedField rf;
        rf.info.name = f.name;
        rf.info.original_index = order_index;
        rf.info.is_pinned_last = f.is_flexible_array;
        rf.source_line = f.source_line;
        rf.source_end_line = f.source_end_line;
        rf.type_name = f.type_text;

        // Inline annotation override (`// @struct-align:`) on the line above —
        // wins over everything else.
        auto annot_it = annotations_by_field_line_.find(f.source_line);
        if (annot_it != annotations_by_field_line_.end() && annot_it->second.alignment > 0)
        {
            rf.info.type = PrimitiveType::CUSTOM_TYPE;
            rf.info.type_info.size = annot_it->second.size;
            rf.info.type_info.alignment = annot_it->second.alignment;
            rf.kind = ResolutionKind::CustomAnnotated;
            return rf;
        }

        const auto fail = [&](std::string message)
        {
            diags.warnings.push_back(detail::makeDiag(core::diag::UNKNOWN_TYPE,
                                                      core::Severity::Warning,
                                                      std::move(message),
                                                      filename,
                                                      f.source_line,
                                                      scope_name,
                                                      f.name));
            return std::nullopt;
        };

        std::optional<TypeResult> type;
        if (f.is_pointer || f.is_reference)
        {
            // Pointers don't depend on their pointee.
            type = pointerType();
            if (f.is_member_fn_pointer && platform_ != TargetPlatform::X86_64_WINDOWS)
                type->ti.size *= 2; // Itanium: {ptr, this-adjustment}
        }
        else
            type = resolveTypeId(f.base_type_tokens, 0);

        if (!type)
            return fail("Type '" + detail::joinTokens(stripQualifiers(f.base_type_tokens)) +
                        "' could not be resolved; field '" + f.name + "' skipped");

        for (std::size_t i = 0; i < f.array_dims.size(); ++i)
        {
            std::size_t extent = f.array_dims[i];
            if (i < f.array_dim_exprs.size() && !f.array_dim_exprs[i].empty())
            {
                const auto v = evaluateSize(f.array_dim_exprs[i]);
                if (!v)
                    return fail("Array size '" + detail::compactName(f.array_dim_exprs[i]) +
                                "' could not be evaluated; field '" + f.name + "' skipped");
                extent = *v;
            }
            type->ti.size *= extent;
            if (type->kind == ResolutionKind::Primitive || type->kind == ResolutionKind::Pointer)
                type->kind = ResolutionKind::Array;
        }

        if (f.is_field_packed)
            type->ti.alignment = 1;
        const auto align = evaluateAlignment(f.align_exprs);
        if (!align)
            return fail("Alignment of field '" + f.name + "' could not be evaluated; skipped");

        rf.info.type = type->prim;
        rf.info.type_info = { type->ti.size, std::max(type->ti.alignment, *align) };
        rf.kind = type->kind;
        rf.is_non_pod = type->is_non_pod;
        return rf;
    }

    TypeResult pointerType() const
    {
        return { getTypeInfo(PrimitiveType::POINTER, platform_),
                 PrimitiveType::POINTER,
                 ResolutionKind::Pointer };
    }

    // Resolves a complete type-id, e.g. a template argument or alias target.
    std::optional<TypeResult> resolveTypeId(const std::vector<std::string>& tokens, int depth) const
    {
        const auto id = detail::parseTypeId(tokens);
        return id ? resolveAlias(*id, depth) : std::nullopt;
    }

    std::optional<TypeResult> resolveAlias(const TypeAlias& alias, int depth) const
    {
        if (depth > kMaxDepth)
            return std::nullopt;
        std::optional<TypeResult> r =
            alias.is_pointer ? pointerType() : resolveNamed(alias.type_tokens, depth + 1);
        for (const auto& dim : alias.array_dims)
        {
            if (!r)
                return std::nullopt;
            const auto n = evaluateSize(dim, depth + 1);
            if (!n)
                return std::nullopt;
            r->ti.size *= *n;
        }
        return r;
    }

    // ADR-0005 ladder for a type without pointer/array decoration.
    std::optional<TypeResult> resolveNamed(const std::vector<std::string>& raw, int depth) const
    {
        if (depth > kMaxDepth)
            return std::nullopt;
        std::vector<std::string> toks = stripQualifiers(raw);
        if (auto p = detail::recognizePrimitiveType(toks))
            return primitive(*p);
        if (toks.size() > 1 && toks[0] == "::")
            toks.erase(toks.begin());
        if (toks.empty())
            return std::nullopt;

        const std::string name = detail::compactName(toks);
        const bool in_std = toks.size() > 2 && toks[0] == "std";

        // Names declared in this file shadow the stdlib table unless the user
        // wrote `std::` explicitly.
        if (!in_std)
        {
            if (auto r = lookupInFile(name, depth))
                return *r;
        }

        // Explicit user configuration beats heuristics.
        for (const auto& [key, entry] : registry_)
            if (sameTypeName(key, name))
                return TypeResult{ { entry.size, std::max<std::size_t>(entry.align, 1) },
                                   PrimitiveType::CUSTOM_TYPE,
                                   ResolutionKind::CustomRegistry };

        if (auto r = tryStdlib(toks, depth))
            return r;
        if (toks.size() == 1)
            return wellKnownType(name);
        return std::nullopt;
    }

    TypeResult primitive(PrimitiveType p) const
    {
        return { getTypeInfo(p, platform_), p, ResolutionKind::Primitive };
    }

    static std::string qualify(const std::string& prefix, const std::string& name)
    {
        std::string key = prefix;
        if (!key.empty())
            key += "::";
        key += name;
        return key;
    }

    // Outer optional: was the name found? Inner: is its layout known?
    std::optional<std::optional<TypeResult>> lookupInFile(const std::string& name, int depth) const
    {
        // Innermost scope first: A::B::name, A::name, name.
        std::string prefix = scope_path_;
        while (true)
        {
            const std::string key = qualify(prefix, name);
            if (const auto* e = cascade_.findEntry(key))
            {
                if (!e->is_known)
                    return std::optional<TypeResult>{};
                return std::optional<TypeResult>{ TypeResult{ { e->size, e->alignment },
                                                              PrimitiveType::CUSTOM_TYPE,
                                                              ResolutionKind::CustomCascade,
                                                              e->is_non_pod } };
            }
            if (auto td = typedefs_.find(key); td != typedefs_.end())
                return std::optional<TypeResult>{ primitive(td->second) };
            if (scopes_ != nullptr)
                if (auto al = scopes_->aliases.find(key); al != scopes_->aliases.end())
                    return resolveAlias(al->second, depth + 1);
            if (prefix.empty())
                break;
            const std::size_t cut = prefix.rfind("::");
            prefix = cut == std::string::npos ? std::string{} : prefix.substr(0, cut);
        }
        // Aliases at namespace level are registered without their namespace.
        if (const std::size_t cut = name.rfind("::");
            cut != std::string::npos && name.find('<') == std::string::npos)
        {
            const std::string bare = name.substr(cut + 2);
            if (auto td = typedefs_.find(bare); td != typedefs_.end())
                return std::optional<TypeResult>{ primitive(td->second) };
            if (scopes_ != nullptr)
                if (auto al = scopes_->aliases.find(bare); al != scopes_->aliases.end())
                    return resolveAlias(al->second, depth + 1);
        }
        return std::nullopt;
    }

    static bool sameTypeName(std::string_view a, std::string_view b)
    {
        std::size_t i = 0;
        std::size_t j = 0;
        while (true)
        {
            while (i < a.size() && a[i] == ' ')
                ++i;
            while (j < b.size() && b[j] == ' ')
                ++j;
            if (i == a.size() || j == b.size())
                return i == a.size() && j == b.size();
            if (a[i++] != b[j++])
                return false;
        }
    }

    std::optional<long long> evaluate(const std::vector<std::string>& expr, int depth) const
    {
        if (depth > kMaxDepth)
            return std::nullopt;
        const auto lookup = [&](const std::string& name) -> std::optional<long long>
        {
            if (scopes_ == nullptr)
                return std::nullopt;
            std::string prefix = scope_path_;
            while (true)
            {
                const std::string key = qualify(prefix, name);
                if (auto it = scopes_->constants.find(key); it != scopes_->constants.end())
                    return evaluate(it->second, depth + 1);
                if (prefix.empty())
                    break;
                const std::size_t cut = prefix.rfind("::");
                prefix = cut == std::string::npos ? std::string{} : prefix.substr(0, cut);
            }
            // `Color::Count`, `ns::kMax`
            if (const std::size_t cut = name.rfind("::"); cut != std::string::npos)
                if (auto it = scopes_->constants.find(name.substr(cut + 2));
                    it != scopes_->constants.end())
                    return evaluate(it->second, depth + 1);
            return std::nullopt;
        };
        const auto type_query = [&](const std::vector<std::string>& type,
                                    bool want_align) -> std::optional<long long>
        {
            const auto r = resolveTypeId(type, depth + 1);
            if (!r)
                return std::nullopt;
            return static_cast<long long>(want_align ? r->ti.alignment : r->ti.size);
        };
        return ConstExprEvaluator(expr, lookup, type_query).evaluate();
    }

    static std::vector<std::string> stripQualifiers(const std::vector<std::string>& toks)
    {
        std::vector<std::string> out;
        for (const auto& t : toks)
        {
            if (t == "const" || t == "volatile" || t == "mutable")
                continue;
            out.push_back(t);
        }
        return out;
    }

    // Types from <wchar.h>, <time.h>, <windows.h> and kernel headers whose
    // definition is fixed by the platform.
    std::optional<TypeResult> wellKnownType(const std::string& name) const
    {
        const bool win = platform_ == TargetPlatform::X86_64_WINDOWS;
        const bool x64 = platform_ != TargetPlatform::X86_32;
        if (name == "wchar_t")
            return primitive(win ? PrimitiveType::UINT16 : PrimitiveType::INT32);
        if (name == "time_t")
            return primitive(x64 ? PrimitiveType::INT64 : PrimitiveType::INT32);
        if (x64 && (name == "__int128" || name == "__int128_t" || name == "__uint128_t"))
            return TypeResult{ { 16, 16 }, PrimitiveType::CUSTOM_TYPE, ResolutionKind::Primitive };
        static const std::map<std::string, PrimitiveType> table = {
            { "u8", PrimitiveType::UINT8 },       { "u16", PrimitiveType::UINT16 },
            { "u32", PrimitiveType::UINT32 },     { "u64", PrimitiveType::UINT64 },
            { "s8", PrimitiveType::INT8 },        { "s16", PrimitiveType::INT16 },
            { "s32", PrimitiveType::INT32 },      { "s64", PrimitiveType::INT64 },
            { "__u8", PrimitiveType::UINT8 },     { "__u16", PrimitiveType::UINT16 },
            { "__u32", PrimitiveType::UINT32 },   { "__u64", PrimitiveType::UINT64 },
            { "BYTE", PrimitiveType::UINT8 },     { "WORD", PrimitiveType::UINT16 },
            { "DWORD", PrimitiveType::UINT32 },   { "BOOL", PrimitiveType::INT32 },
            { "HANDLE", PrimitiveType::POINTER },
        };
        if (auto it = table.find(name); it != table.end())
            return primitive(it->second);
        return std::nullopt;
    }

    static std::size_t roundUp(std::size_t v, std::size_t a)
    {
        return a <= 1 ? v : (v + a - 1) / a * a;
    }

    static TypeResult stdType(std::size_t size, std::size_t align, bool non_pod = true)
    {
        return {
            { size, align }, PrimitiveType::CUSTOM_TYPE, ResolutionKind::CustomStdlib, non_pod
        };
    }

    // Layer 5: `std::name`, `name`, `std::name<Args...>`.
    std::optional<TypeResult> tryStdlib(const std::vector<std::string>& toks, int depth) const
    {
        std::size_t open = 0;
        while (open < toks.size() && toks[open] != "<")
            ++open;
        const std::string name =
            detail::compactName({ toks.begin(), toks.begin() + static_cast<std::ptrdiff_t>(open) });
        const std::string bare(core::detail::stripStdPrefix(name));

        if (bare.rfind("chrono::", 0) == 0)
        {
            // Every standard duration / time_point is one 64-bit count on the
            // platforms we model.
            const std::string t = bare.substr(8);
            static const std::set<std::string> known = {
                "nanoseconds",
                "microseconds",
                "milliseconds",
                "seconds",
                "system_clock::time_point",
                "steady_clock::time_point",
                "high_resolution_clock::time_point",
                "system_clock::duration",
                "steady_clock::duration",
                "high_resolution_clock::duration",
            };
            if (known.count(t) != 0)
            {
                const TypeInfo ti = getTypeInfo(PrimitiveType::INT64, platform_);
                return stdType(ti.size, ti.alignment);
            }
            return std::nullopt;
        }

        std::vector<std::vector<std::string>> args;
        if (open < toks.size())
        {
            if (toks.back() != ">")
                return std::nullopt; // vector<int>::iterator
            args.emplace_back();
            int nesting = 0;
            for (std::size_t i = open + 1; i + 1 < toks.size(); ++i)
            {
                const auto& t = toks[i];
                if (t == "<" || t == "(")
                    ++nesting;
                else if (t == ">" || t == ")")
                    --nesting;
                if (nesting < 0)
                    return std::nullopt;
                if (t == "," && nesting == 0)
                    args.emplace_back();
                else
                    args.back().push_back(t);
            }
        }

        const bool msvc = stdlib_impl_ == core::StdlibImpl::MsvcStl;
        const bool libcxx = stdlib_impl_ == core::StdlibImpl::Libcxx;
        const std::size_t ptr = getTypeInfo(PrimitiveType::POINTER, platform_).size;
        const auto arg = [&](std::size_t i) -> std::optional<TypeResult>
        { return i < args.size() ? resolveTypeId(args[i], depth + 1) : std::nullopt; };

        if (bare == "array" && args.size() == 2)
        {
            const auto t = arg(0);
            const auto n = evaluateSize(args[1], depth + 1);
            if (!t || !n || *n == 0)
                return std::nullopt;
            return stdType(t->ti.size * *n, t->ti.alignment, t->is_non_pod);
        }
        if (bare == "optional" && args.size() == 1)
        {
            const auto t = arg(0);
            if (!t)
                return std::nullopt;
            return stdType(roundUp(t->ti.size + 1, t->ti.alignment), t->ti.alignment);
        }
        if (bare == "atomic" && args.size() == 1)
        {
            const auto t = arg(0);
            if (!t || t->ti.size == 0)
                return std::nullopt;
            const bool pow2 = (t->ti.size & (t->ti.size - 1)) == 0;
            const std::size_t natural = pow2 && t->ti.size <= 2 * ptr ? t->ti.size : 1;
            return stdType(t->ti.size, std::max(t->ti.alignment, natural));
        }
        if ((bare == "pair" || bare == "variant") && !args.empty())
        {
            std::vector<FieldInfo> members;
            for (std::size_t i = 0; i < args.size(); ++i)
            {
                const auto t = arg(i);
                if (!t)
                    return std::nullopt;
                members.push_back({ "", PrimitiveType::CUSTOM_TYPE, t->ti, i });
            }
            if (bare == "pair")
            {
                const auto l = computeLayout("", members);
                return stdType(l.total_size, l.total_alignment);
            }
            std::size_t size = 0;
            std::size_t align = 1;
            for (const auto& m : members)
            {
                size = std::max(size, m.type_info.size);
                align = std::max(align, m.type_info.alignment);
            }
            const std::size_t index = libcxx ? 4 : 1; // discriminator size
            align = std::max(align, index);
            return stdType(roundUp(roundUp(size, index) + index, align), align);
        }
        if (bare == "bitset" && args.size() == 1)
        {
            const auto n = evaluateSize(args[0], depth + 1);
            if (!n || *n == 0)
                return std::nullopt;
            const std::size_t word = msvc ? (*n <= 32 ? 4 : 8) : ptr;
            return stdType(roundUp(*n, word * 8) / 8, word);
        }
        if (bare == "vector" && args.size() == 1 && args[0].size() == 1 && args[0][0] == "bool")
            return stdType(msvc ? 4 * ptr : (libcxx ? 3 : 5) * ptr, ptr);
        if (bare == "span" && args.size() == 1)
            return stdType(2 * ptr, ptr);

        // A custom deleter / allocator / container may add state.
        const std::size_t max_args =
            (bare == "map" || bare == "multimap" || bare == "unordered_map" ||
             bare == "unordered_multimap")
                ? 3
            : (bare == "set" || bare == "multiset" || bare == "unordered_set") ? 2
                                                                               : 1;
        if (args.size() > max_args)
            return std::nullopt;

        if (auto e = core::lookupStdlibType(name, platform_, stdlib_impl_))
            return stdType(e->size, e->alignment);
        return std::nullopt;
    }

    TargetPlatform platform_;
    core::StdlibImpl stdlib_impl_;
    const std::map<std::string, PrimitiveType>& typedefs_;
    const std::map<std::string, core::ConfigTypeEntry>& registry_;
    const CascadeLookup& cascade_;
    const ScopeResult* scopes_ = nullptr;
    std::string scope_path_;
    std::map<std::size_t, Annotation> annotations_by_field_line_;
};

} // namespace core::parser
