#pragma once

#include "core/analysis_result.hpp"
#include "core/diagnostic.hpp"

#include "parser/scope_stage.hpp"
#include "parser/tokenizer.hpp"

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// Stage 3 of the lightweight parser — field classification.
// Spec: ADR-0010 §"Stage 3: Field classification — rules".
//
// Given a single ScopeInfo discovered by Stage 2 and the clean source from
// Stage 1, walks the scope body's top-level statements and classifies each:
//   - access specifier → skip silently
//   - virtual method   → mark struct polymorphic, no optimization (ADR-0012)
//   - non-virtual method / ctor / dtor → skip, aggregate METHOD_SKIPPED info
//   - static member    → skip, aggregate STATIC_FIELD_SKIPPED info
//   - bitfield         → mark struct, no optimization (BITFIELD_DETECTED)
//   - nested type      → already handled by Stage 2; consume trailing field if any
//   - field declaration → parse via declarator parser (Q1, Q2 rules)
//
// Stage 3 emits ParsedField values; type resolution (size/alignment) happens
// in Stage 4 (TypeResolver, ADR-0005).

namespace core::parser
{

struct ParsedField
{
    std::string name;
    std::vector<std::string> base_type_tokens; // joined-by-space gives the base type
    bool is_pointer = false;                   // T* or T(*name)(...)
    bool is_reference = false;                 // T&
    bool is_function_pointer = false;          // T (*name)(args)
    bool is_bitfield = false;                  // T name : N
    std::size_t bitfield_width = 0;
    std::vector<std::size_t> array_dims; // T name[N1][N2] → [N1, N2]
    std::size_t source_line = 0;         // 1-based, from token line
    std::size_t original_index = 0;      // position within the struct
};

struct FieldsResult
{
    std::vector<ParsedField> fields;

    // Struct-level flags that propagate to ScopeInfo / OptimizationResult
    bool has_bitfield = false;            // → exclude from optimization
    bool is_polymorphic = false;          // → exclude from optimization (vtable not modeled v1.0)
    bool has_unsupported_feature = false; // template member, auto, decltype, fn-ptr-in-array

    bool has_no_unique_address = false; // → warn once; field still analyzed normally

    // Raw bitfield fields kept for total-size computation in the pipeline.
    // They are NOT in `fields`; the pipeline merges both lists by original_index.
    std::vector<ParsedField> bitfields;

    // Aggregate info counts (emit one info diagnostic per non-zero count)
    std::size_t methods_skipped = 0;
    std::size_t static_fields_skipped = 0;

    // Tracks lines where MULTIPLE_DECL_ON_LINE was already emitted (dedup).
    std::set<std::size_t> multi_decl_warned_lines;
};

namespace detail
{

class FieldClassifier
{
public:
    FieldClassifier(std::string_view clean_source,
                    const ScopeInfo& scope,
                    const std::string& filename,
                    core::AnalysisResult& diagnostics)
        : body_(extractBody(clean_source, scope)), tokens_(tokenize(body_)), scope_(scope),
          filename_(filename), diagnostics_(diagnostics)
    {
    }

    FieldClassifier(const FieldClassifier&) = delete;
    FieldClassifier(FieldClassifier&&) = delete;
    FieldClassifier& operator=(const FieldClassifier&) = delete;
    FieldClassifier& operator=(FieldClassifier&&) = delete;

    FieldsResult run()
    {
        parseBody();
        emitAggregateDiagnostics();
        return std::move(result_);
    }

private:
    static std::string extractBody(std::string_view src, const ScopeInfo& s)
    {
        // The body byte range from Stage 2 covers the `{` ... `}` brace pair
        // inclusively. Skip the opening `{` and stop before the closing `}`.
        if (s.body_end <= s.body_start)
            return {};
        const std::size_t from = s.body_start + 1;
        if (from >= src.size())
            return {};
        const std::size_t to = (s.body_end < src.size()) ? s.body_end : src.size();
        if (to <= from)
            return {};
        return std::string(src.substr(from, to - from));
    }

    // ─── State ────────────────────────────────────────────────────────────

    const std::string body_;
    const std::vector<Token> tokens_;
    const ScopeInfo& scope_;
    const std::string& filename_;
    core::AnalysisResult& diagnostics_;
    FieldsResult result_;
    std::size_t pos_ = 0;

    // ─── Token cursor helpers ─────────────────────────────────────────────

    bool atEnd() const
    {
        return pos_ >= tokens_.size();
    }
    const Token& peek(std::size_t ahead = 0) const
    {
        return tokens_[pos_ + ahead];
    }
    void advance()
    {
        ++pos_;
    }

    void pushWarn(std::string_view code, std::string msg, std::size_t line)
    {
        core::Diagnostic d;
        d.code = std::string(code);
        d.severity = core::Severity::Warning;
        d.message = std::move(msg);
        d.location.file = filename_;
        d.location.line = line;
        d.struct_name = scope_.name.empty() ? std::optional<std::string>{}
                                            : std::optional<std::string>{ scope_.name };
        diagnostics_.warnings.push_back(std::move(d));
    }

    void pushInfo(std::string_view code, std::string msg, std::size_t line)
    {
        core::Diagnostic d;
        d.code = std::string(code);
        d.severity = core::Severity::Info;
        d.message = std::move(msg);
        d.location.file = filename_;
        d.location.line = line;
        d.struct_name = scope_.name.empty() ? std::optional<std::string>{}
                                            : std::optional<std::string>{ scope_.name };
        diagnostics_.warnings.push_back(std::move(d)); // info severity also lives in warnings[]
    }

    // ─── Statement collection ────────────────────────────────────────────

    // Collects tokens of the current statement up to ';'. For statements that
    // open a nested type body (struct/class/union { ... }), continues past
    // the closing '}' so trailing instance names like `struct X {...} inst;`
    // are captured as part of the same statement. For inline method bodies
    // (`int f() { ... }`), stops at the '}' since there is no trailing ';'.
    std::vector<Token> collectStatement()
    {
        std::vector<Token> stmt;
        bool is_class_decl = false;
        while (!atEnd())
        {
            const auto& t = peek();
            if (t.text == ";")
            {
                advance();
                break;
            }
            if (t.text == "}")
            {
                // Outer scope closing — leave for caller.
                break;
            }
            if (stmt.empty() && t.is_id &&
                (t.text == "struct" || t.text == "class" || t.text == "union"))
            {
                is_class_decl = true;
            }
            if (t.text == "{")
            {
                stmt.push_back(t);
                advance();
                int depth = 1;
                while (!atEnd() && depth > 0)
                {
                    if (peek().text == "{")
                        ++depth;
                    else if (peek().text == "}")
                        --depth;
                    stmt.push_back(peek());
                    advance();
                }
                if (is_class_decl)
                {
                    // Continue collecting trailing declarator (e.g., `inst;`).
                    continue;
                }
                // Inline method body — statement ends at the closing brace;
                // consume optional trailing ';'.
                if (!atEnd() && peek().text == ";")
                    advance();
                break;
            }
            stmt.push_back(t);
            advance();
        }
        return stmt;
    }

    // ─── Body walker ─────────────────────────────────────────────────────

    void parseBody()
    {
        while (!atEnd())
        {
            // Access specifiers terminate with ':' (not ';') — handle here so
            // they don't get glued onto the following field declaration.
            if (peek().is_id && pos_ + 1 < tokens_.size() && tokens_[pos_ + 1].text == ":" &&
                (peek().text == "public" || peek().text == "private" || peek().text == "protected"))
            {
                pos_ += 2;
                continue;
            }
            classifyStatement(collectStatement());
        }
    }

    // ─── Classification ──────────────────────────────────────────────────

    void classifyStatement(std::vector<Token> stmt)
    {
        if (stmt.empty())
            return;
        const std::size_t start_line = stmt.front().line;

        // Access specifier: `public:` / `private:` / `protected:`
        if (stmt.size() >= 2 && stmt[0].is_id && stmt[1].text == ":" &&
            (stmt[0].text == "public" || stmt[0].text == "private" || stmt[0].text == "protected"))
        {
            return;
        }

        // Detect `virtual` / `override` / `final` anywhere in the statement.
        for (const auto& t : stmt)
        {
            if (t.is_id && (t.text == "virtual" || t.text == "override" || t.text == "final"))
            {
                if (!result_.is_polymorphic)
                {
                    result_.is_polymorphic = true;
                    pushWarn(core::diag::VIRTUAL_METHOD_DETECTED,
                             "Struct '" + scope_.name +
                                 "' is polymorphic; layout includes a synthesized "
                                 "vtable pointer at offset 0 (ADR-0012)",
                             start_line);
                }
                return;
            }
        }

        // Detect [[no_unique_address]] — C++20 attribute allowing storage overlap
        // with empty-type members. v1.x: warn once; field is still analyzed as
        // a normal field (overlap not modeled — ADR-0012 v2.0).
        for (std::size_t k = 0; k + 2 < stmt.size(); ++k)
        {
            if (stmt[k].text == "[[" && stmt[k + 1].is_id &&
                stmt[k + 1].text == "no_unique_address" && stmt[k + 2].text == "]]")
            {
                if (!result_.has_no_unique_address)
                {
                    result_.has_no_unique_address = true;
                    pushWarn(core::diag::NO_UNIQUE_ADDRESS_DETECTED,
                             "Field in '" + scope_.name +
                                 "' uses [[no_unique_address]]; conditional storage "
                                 "overlap not modeled (v2.0 — ADR-0012)",
                             start_line);
                }
                stmt.erase(stmt.begin() + static_cast<std::ptrdiff_t>(k),
                           stmt.begin() + static_cast<std::ptrdiff_t>(k) + 3);
                break;
            }
        }

        // Leading-keyword skips.
        if (!stmt.empty() && stmt[0].is_id)
        {
            const auto t0 = stmt[0].text;
            if (t0 == "static")
            {
                ++result_.static_fields_skipped;
                return;
            }
            if (t0 == "friend" || t0 == "using" || t0 == "enum" || t0 == "typedef")
            {
                return;
            }
            if (t0 == "template")
            {
                if (!result_.has_unsupported_feature)
                {
                    result_.has_unsupported_feature = true;
                    pushWarn(core::diag::UNSUPPORTED_FEATURE,
                             "Member template not modeled in v1.0",
                             start_line);
                }
                return;
            }
            if (t0 == "auto" || t0 == "decltype")
            {
                if (!result_.has_unsupported_feature)
                {
                    result_.has_unsupported_feature = true;
                    pushWarn(core::diag::UNSUPPORTED_FEATURE,
                             "auto/decltype field type not modeled in v1.0",
                             start_line);
                }
                return;
            }
            if (t0 == "struct" || t0 == "class" || t0 == "union")
            {
                handleNestedTypeStatement(stmt, start_line);
                return;
            }
        }

        if (stmt.empty())
            return;

        // Detect destructor `~Name(...)` — first token is `~`
        if (stmt[0].text == "~")
        {
            ++result_.methods_skipped;
            return;
        }

        // Detect method: any `(` in the statement, not in fn-ptr pattern.
        std::size_t paren_pos = stmt.size();
        for (std::size_t k = 0; k < stmt.size(); ++k)
        {
            if (stmt[k].text == "(")
            {
                paren_pos = k;
                break;
            }
        }
        if (paren_pos != stmt.size())
        {
            // Possibly a method, ctor, or function pointer field.
            if (!isFunctionPointerPattern(stmt, paren_pos))
            {
                ++result_.methods_skipped;
                return;
            }
            // Function pointer field — fall through to declarator parser.
        }

        // It's a field declaration (regular, fn-ptr, or bitfield).
        parseFieldStatement(stmt, start_line);
    }

    // ─── Function-pointer pattern recognition (ADR-0010 Q1) ──────────────

    static bool isFunctionPointerPattern(const std::vector<Token>& stmt, std::size_t paren_pos)
    {
        // Pattern: <base-type-tokens> ( * <id> ) ( <args> )
        if (paren_pos + 4 >= stmt.size())
            return false;
        if (stmt[paren_pos].text != "(")
            return false;
        if (stmt[paren_pos + 1].text != "*")
            return false;
        if (!stmt[paren_pos + 2].is_id)
            return false;
        if (stmt[paren_pos + 3].text != ")")
            return false;
        if (stmt[paren_pos + 4].text != "(")
            return false;
        return true;
    }

    // ─── Nested type handling (Q3) ───────────────────────────────────────

    void handleNestedTypeStatement(const std::vector<Token>& stmt, std::size_t start_line)
    {
        // Statement layout possibilities:
        //   struct Inner;                                  forward decl (ignored)
        //   struct Inner { ... };                          nested type, no field
        //   struct Inner { ... } inner;                    nested type + 1 field
        //   struct Inner { ... } a, b;                     nested type + multi-decl
        //   struct { ... } anon_field;                     anonymous nested
        //
        // Stage 2 has already emitted the nested ScopeInfo (and any warnings).
        // Stage 3's job is to recognize the trailing field(s) — if any — and
        // emit them with base_type = inner type name.

        // Find the inner type name: the identifier directly after struct/class/union,
        // before `{` or `:` or `;` or `(`.
        std::string inner_type_name;
        std::size_t k = 1;
        // Skip attributes.
        while (k < stmt.size() && (stmt[k].text == "[[" || stmt[k].text == "__attribute__"))
        {
            if (stmt[k].text == "[[")
            {
                int depth = 1;
                ++k;
                while (k < stmt.size() && depth > 0)
                {
                    if (stmt[k].text == "[[")
                        ++depth;
                    else if (stmt[k].text == "]]")
                        --depth;
                    ++k;
                }
            }
            else if (stmt[k].text == "__attribute__")
            {
                ++k;
                if (k < stmt.size() && stmt[k].text == "(")
                {
                    int depth = 1;
                    ++k;
                    while (k < stmt.size() && depth > 0)
                    {
                        if (stmt[k].text == "(")
                            ++depth;
                        else if (stmt[k].text == ")")
                            --depth;
                        ++k;
                    }
                }
            }
        }
        if (k < stmt.size() && stmt[k].is_id)
        {
            inner_type_name = std::string(stmt[k].text);
            ++k;
        }

        // Skip until `}` of the nested type's body.
        // The body must be `{ ... }` somewhere in the statement.
        std::size_t body_close = stmt.size();
        for (std::size_t i = k; i < stmt.size(); ++i)
        {
            if (stmt[i].text == "{")
            {
                int depth = 1;
                std::size_t j = i + 1;
                while (j < stmt.size() && depth > 0)
                {
                    if (stmt[j].text == "{")
                        ++depth;
                    else if (stmt[j].text == "}")
                        --depth;
                    ++j;
                }
                if (depth == 0)
                    body_close = j; // points one past `}`
                break;
            }
        }

        if (body_close == stmt.size())
        {
            // No body — forward declaration or simple decl; nothing to emit.
            return;
        }

        // After the body, any remaining tokens form a declarator list with
        // base_type = inner_type_name.
        if (body_close >= stmt.size())
        {
            return;
        }

        std::vector<Token> rest(stmt.begin() + static_cast<std::ptrdiff_t>(body_close), stmt.end());
        if (rest.empty())
            return;

        if (inner_type_name.empty())
        {
            // Anonymous nested struct/union with trailing field — Stage 2 already
            // warned ANONYMOUS_STRUCT. We can't resolve the type → leave it.
            return;
        }

        // The IN_FILE_CASCADE_USED info diagnostic is emitted by Stage 4
        // (resolve_stage) when cascade lookup actually fires — ADR-0003
        // requires "at most once per struct", and Stage 4 is the authoritative
        // source. Stage 3 simply parses the trailing declarator(s).

        parseDeclaratorList(/*base=*/{ inner_type_name }, rest, start_line);
    }

    // ─── Field statement parser ──────────────────────────────────────────

    void parseFieldStatement(const std::vector<Token>& stmt, std::size_t start_line)
    {
        // Strip leading qualifiers (const/volatile/mutable).
        std::vector<Token> work;
        work.reserve(stmt.size());
        for (const auto& t : stmt)
        {
            if (t.is_id && (t.text == "const" || t.text == "volatile" || t.text == "mutable"))
                continue;
            work.push_back(t);
        }
        if (work.empty())
            return;

        // Walk forward to identify base-type tokens. Base-type tokens are:
        //   identifiers, ::, and balanced <...> template arguments.
        // Stop on the first *, &, (, ,, ;, =, [, :.
        std::vector<std::string> base_tokens;
        std::size_t k = 0;
        while (k < work.size())
        {
            const auto& t = work[k];
            if (t.is_id || t.text == "::")
            {
                base_tokens.emplace_back(t.text);
                ++k;
                continue;
            }
            if (t.text == "<")
            {
                // Balanced template argument list
                base_tokens.emplace_back(t.text);
                ++k;
                int depth = 1;
                while (k < work.size() && depth > 0)
                {
                    if (work[k].text == "<")
                        ++depth;
                    else if (work[k].text == ">")
                        --depth;
                    base_tokens.emplace_back(work[k].text);
                    ++k;
                }
                continue;
            }
            break;
        }

        // If we consumed everything and the very last token is an identifier,
        // it's a name-only declaration (e.g., `int x;` after qualifier strip).
        // Convention: name = last identifier of base_tokens.
        std::vector<Token> declarator_tokens(work.begin() + static_cast<std::ptrdiff_t>(k),
                                             work.end());

        bool first_is_name = false;
        std::string first_name;
        if (declarator_tokens.empty() || declarator_tokens.front().text == "," ||
            declarator_tokens.front().text == "=" || declarator_tokens.front().text == "[" ||
            declarator_tokens.front().text == ":")
        {
            // The last accumulated identifier is the field name.
            if (!base_tokens.empty())
            {
                first_name = base_tokens.back();
                base_tokens.pop_back();
                first_is_name = true;
            }
        }

        if (base_tokens.empty())
        {
            // No type left — bail out (probably a parse situation we can't handle).
            return;
        }

        parseDeclaratorList(base_tokens, declarator_tokens, start_line, first_is_name, first_name);
    }

    // Variant entry: when the first declarator's name is already known (from
    // base-type accumulation collapsing onto the name).
    void parseDeclaratorList(const std::vector<std::string>& base_tokens,
                             const std::vector<Token>& decl_tokens,
                             std::size_t start_line,
                             bool first_decl_inline_name = false,
                             const std::string& first_inline_name = "")
    {
        // Split decl_tokens on top-level commas (commas not inside (), [], <>).
        std::vector<std::vector<Token>> declarators;
        std::vector<Token> current;
        int depth_paren = 0, depth_brk = 0, depth_ang = 0;

        for (const auto& t : decl_tokens)
        {
            if (t.text == "(")
                ++depth_paren;
            else if (t.text == ")")
                --depth_paren;
            else if (t.text == "[")
                ++depth_brk;
            else if (t.text == "]")
                --depth_brk;
            else if (t.text == "<")
                ++depth_ang;
            else if (t.text == ">")
                --depth_ang;

            if (t.text == "," && depth_paren == 0 && depth_brk == 0 && depth_ang == 0)
            {
                declarators.push_back(std::move(current));
                current.clear();
                continue;
            }
            current.push_back(t);
        }
        if (!current.empty() || first_decl_inline_name)
            declarators.push_back(std::move(current));

        if (declarators.empty() && !first_decl_inline_name)
            return;

        // Emit MULTIPLE_DECL_ON_LINE once per source line for multi-decls.
        const std::size_t total_decls =
            declarators.size() + (first_decl_inline_name && declarators.empty() ? 1 : 0);
        if (total_decls > 1 && result_.multi_decl_warned_lines.find(start_line) ==
                                   result_.multi_decl_warned_lines.end())
        {
            result_.multi_decl_warned_lines.insert(start_line);
            pushWarn(core::diag::MULTIPLE_DECL_ON_LINE,
                     "Multi-declarator line — per-declarator pointer-binding honored",
                     start_line);
        }

        for (std::size_t idx = 0; idx < declarators.size(); ++idx)
        {
            ParsedField field;
            field.base_type_tokens = base_tokens;
            field.source_line = start_line;
            // original_index counts ALL declarations (regular + bitfield) so the
            // pipeline can reconstruct true declaration order when merging both lists.
            field.original_index = result_.fields.size() + result_.bitfields.size();

            const bool inline_name = first_decl_inline_name && idx == 0;
            parseSingleDeclarator(
                declarators[idx], field, inline_name ? first_inline_name : std::string{});

            if (field.is_bitfield)
            {
                if (!result_.has_bitfield)
                {
                    result_.has_bitfield = true;
                    pushWarn(core::diag::BITFIELD_DETECTED,
                             "Struct '" + scope_.name +
                                 "' contains bitfield(s); total size modeled, "
                                 "per-field layout and optimization suppressed",
                             field.source_line);
                }
                result_.bitfields.push_back(std::move(field));
                continue;
            }

            if (!field.name.empty())
                result_.fields.push_back(std::move(field));
        }
    }

    void parseSingleDeclarator(const std::vector<Token>& d,
                               ParsedField& field,
                               std::string preassigned_name)
    {
        std::size_t k = 0;

        // Function-pointer pattern: starts with `(` then `*` then id then `)` then `(`.
        if (preassigned_name.empty() && d.size() >= 5 && d[0].text == "(" && d[1].text == "*" &&
            d[2].is_id && d[3].text == ")" && d[4].text == "(")
        {
            field.is_pointer = true;
            field.is_function_pointer = true;
            field.name = std::string(d[2].text);
            // Rest of declarator (args + qualifiers + initializer) — ignored.
            return;
        }

        // Leading pointer/reference modifiers.
        while (k < d.size())
        {
            const auto& t = d[k];
            if (t.text == "*")
            {
                field.is_pointer = true;
                ++k;
                continue;
            }
            if (t.text == "&")
            {
                field.is_reference = true;
                ++k;
                continue;
            }
            if (t.is_id && (t.text == "const" || t.text == "volatile"))
            {
                ++k;
                continue;
            }
            break;
        }

        // Name
        if (!preassigned_name.empty())
        {
            field.name = std::move(preassigned_name);
        }
        else if (k < d.size() && d[k].is_id)
        {
            field.name = std::string(d[k].text);
            ++k;
        }

        // Array suffix(es): [N][M]...
        while (k < d.size() && d[k].text == "[")
        {
            ++k;
            std::size_t dim = 0;
            if (k < d.size() && d[k].is_num)
            {
                try
                {
                    dim = std::stoul(std::string(d[k].text));
                }
                catch (...)
                {
                    dim = 0;
                }
                ++k;
            }
            // Skip until `]`
            while (k < d.size() && d[k].text != "]")
                ++k;
            if (k < d.size())
                ++k;
            field.array_dims.push_back(dim);
        }

        // Bitfield: ` : <N>`
        if (k < d.size() && d[k].text == ":")
        {
            ++k;
            if (k < d.size() && d[k].is_num)
            {
                try
                {
                    field.bitfield_width = std::stoul(std::string(d[k].text));
                }
                catch (...)
                {
                    field.bitfield_width = 0;
                }
                field.is_bitfield = true;
                ++k;
            }
        }

        // Initializer (`= expr` or `{expr}`) — ignored. Already consumed at split level.
    }

    // ─── Aggregate diagnostics (emit once at end) ────────────────────────

    void emitAggregateDiagnostics()
    {
        if (result_.methods_skipped > 0)
        {
            pushInfo(core::diag::METHOD_SKIPPED,
                     "Skipped " + std::to_string(result_.methods_skipped) +
                         " method/ctor/dtor declaration(s) in struct '" + scope_.name + "'",
                     scope_.source_line);
        }
        if (result_.static_fields_skipped > 0)
        {
            pushInfo(core::diag::STATIC_FIELD_SKIPPED,
                     "Skipped " + std::to_string(result_.static_fields_skipped) +
                         " static member(s) in struct '" + scope_.name + "'",
                     scope_.source_line);
        }
    }
};

} // namespace detail

inline FieldsResult classifyFields(std::string_view clean_source,
                                   const ScopeInfo& scope,
                                   const std::string& filename,
                                   core::AnalysisResult& diagnostics)
{
    detail::FieldClassifier c(clean_source, scope, filename, diagnostics);
    return c.run();
}

} // namespace core::parser
