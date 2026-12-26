#pragma once

#include "core/analysis_result.hpp"
#include "core/diagnostic.hpp"

#include "parser/const_expr.hpp"
#include "parser/scope_stage.hpp"
#include "parser/tokenizer.hpp"

#include <algorithm>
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
    bool is_member_fn_pointer = false;         // T (Class::*name)(args)
    bool is_field_packed = false;              // __attribute__((packed)) on the field
    std::size_t bitfield_width = 0;
    std::vector<std::string> bitfield_width_expr; // set when N is not a plain literal
    std::vector<std::size_t> array_dims;          // T name[N1][N2] → [N1, N2]

    // Parallel to array_dims; an entry is non-empty when that extent is an
    // expression (`MAX + 1`) Stage 4 has to evaluate.
    std::vector<std::vector<std::string>> array_dim_exprs;
    std::vector<std::vector<std::string>> align_exprs; // alignas(...) arguments
    bool is_flexible_array = false;                    // T name[] / T name[0]

    std::string type_text;           // type as the user wrote it, for display
    std::size_t source_line = 0;     // 1-based line in the FILE where the field starts
    std::size_t source_end_line = 0; // 1-based line of the terminating `;`
    std::size_t original_index = 0;  // position within the struct
};

struct FieldsResult
{
    std::vector<ParsedField> fields;

    // Struct-level flags that propagate to ScopeInfo / OptimizationResult
    bool has_bitfield = false;            // → exclude from optimization
    bool is_polymorphic = false;          // → exclude from optimization (vtable not modeled v1.0)
    bool has_unsupported_feature = false; // template member, auto, decltype, fn-ptr-in-array

    // A data member exists that we could not turn into a field — the computed
    // layout is incomplete.
    bool has_unmodeled_field = false;

    // The class is not a POD for layout purposes (Itanium C++ ABI §1.1), so a
    // derived class may place its members in this class's tail padding.
    bool is_non_pod = false;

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
        : body_(extractBody(clean_source, scope)), body_offset_(scope.body_start + 1),
          tokens_(tokenizeBody(body_, clean_source, body_offset_)), scope_(scope),
          filename_(filename), diagnostics_(diagnostics),
          private_section_(scope.kind == ScopeInfo::Kind::Class)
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

    // Tokenizes the body, rebases line numbers onto the whole file and drops
    // preprocessor directives (their tokens would corrupt the next statement).
    static std::vector<Token> tokenizeBody(std::string_view body,
                                           std::string_view src,
                                           std::size_t body_offset)
    {
        std::size_t first_line = 0;
        for (std::size_t i = 0; i < body_offset && i < src.size(); ++i)
            if (src[i] == '\n')
                ++first_line;

        const std::vector<Token> raw = tokenize(body);
        std::vector<Token> out;
        out.reserve(raw.size());
        for (std::size_t i = 0; i < raw.size(); ++i)
        {
            if (raw[i].at_line_start && raw[i].text == "#")
            {
                std::size_t line = raw[i].line;
                while (i + 1 < raw.size() && raw[i + 1].line <= line)
                {
                    ++i;
                    const bool last_on_line = i + 1 < raw.size() && raw[i + 1].line > line;
                    if (raw[i].text == "\\" && last_on_line)
                        ++line; // continued on the next line
                }
                continue;
            }
            out.push_back(raw[i]);
            out.back().line += first_line;
        }
        return out;
    }

    // ─── State ────────────────────────────────────────────────────────────

    const std::string body_;
    const std::size_t body_offset_; // of body_ within the clean source
    const std::vector<Token> tokens_;
    const ScopeInfo& scope_;
    const std::string& filename_;
    core::AnalysisResult& diagnostics_;
    FieldsResult result_;
    std::size_t pos_ = 0;
    std::size_t end_line_ = 0; // last line of the statement being classified
    bool private_section_ = false;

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
    //
    // Braces are ambiguous: `int f() { ... }` ends the statement, while
    // `int x{1}, y{2};` and `struct A { ... } a;` continue to the `;`.
    std::vector<Token> collectStatement()
    {
        std::vector<Token> stmt;
        bool is_type_decl = false;
        bool seen_params = false; // a `(` that starts a parameter list
        bool seen_eq = false;
        while (!atEnd())
        {
            const Token t = peek();
            end_line_ = t.line;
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
            if (!stmt.empty() && accessLabelLength() > 0)
                return {}; // `Q_OBJECT public:` — a macro without `;`
            if (t.is_id && isTypeKeyword(t.text) && !seen_params && !seen_eq &&
                std::all_of(stmt.begin(),
                            stmt.end(),
                            [](const Token& p) { return !p.is_id || p.text == "const"; }))
            {
                is_type_decl = true;
            }
            if (t.text == "=")
                seen_eq = true;
            if (t.text == "(")
            {
                if (!seen_eq && (stmt.empty() || !takesParenArgument(stmt.back().text)))
                    seen_params = true;
                copyBalanced(stmt, "(", ")");
                continue;
            }
            if (t.text == "[")
            {
                copyBalanced(stmt, "[", "]");
                continue;
            }
            if (t.text == "{")
            {
                copyBalanced(stmt, "{", "}");
                if (is_type_decl || !seen_params || seen_eq)
                {
                    is_type_decl = is_type_decl && !seen_params;
                    continue;
                }
                // Constructor init list: `: a{1}, b{2} { }`
                if (!atEnd() && (peek().text == "," || peek().text == "{"))
                    continue;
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

    static bool takesParenArgument(std::string_view t)
    {
        return t == "alignas" || t == "_Alignas" || t == "__attribute__" || t == "__declspec" ||
               t == "decltype";
    }

    // Cursor on `open`: appends everything up to the matching `close`.
    void copyBalanced(std::vector<Token>& out, std::string_view open, std::string_view close)
    {
        int depth = 0;
        while (!atEnd())
        {
            const Token t = peek();
            end_line_ = t.line;
            out.push_back(t);
            advance();
            if (t.text == open)
                ++depth;
            else if (t.text == close && --depth == 0)
                return;
        }
    }

    // Number of tokens in an access label at the cursor (`public :`,
    // `public slots :`, `signals :`), or 0.
    std::size_t accessLabelLength() const
    {
        const auto at = [&](std::size_t k)
        { return pos_ + k < tokens_.size() ? tokens_[pos_ + k].text : std::string_view{}; };
        const auto t = at(0);
        if (t == "public" || t == "private" || t == "protected")
        {
            if (at(1) == ":")
                return 2;
            if ((at(1) == "slots" || at(1) == "Q_SLOTS") && at(2) == ":")
                return 3;
        }
        if ((t == "signals" || t == "Q_SIGNALS") && at(1) == ":")
            return 2;
        return 0;
    }

    // ─── Body walker ─────────────────────────────────────────────────────

    void parseBody()
    {
        while (!atEnd())
        {
            // Access specifiers terminate with ':' (not ';') — handle here so
            // they don't get glued onto the following field declaration.
            if (const std::size_t n = accessLabelLength(); n > 0)
            {
                private_section_ = peek().text == "private" || peek().text == "protected";
                pos_ += n;
                continue;
            }
            const std::size_t before = pos_;
            classifyStatement(collectStatement());
            if (pos_ == before)
                advance(); // stray `}` — always make progress
        }
    }

    // ─── Attribute + macro stripping ─────────────────────────────────────

    // One past the bracket matching stmt[open].
    static std::size_t matchClose(const std::vector<Token>& stmt, std::size_t open)
    {
        const auto o = stmt[open].text;
        const std::string_view c = o == "(" ? ")" : o == "{" ? "}" : o == "[[" ? "]]" : "]";
        int depth = 0;
        for (std::size_t i = open; i < stmt.size(); ++i)
        {
            if (stmt[i].text == o)
                ++depth;
            else if (stmt[i].text == c && --depth == 0)
                return i + 1;
        }
        return stmt.size();
    }

    struct FieldAttributes
    {
        std::vector<std::vector<std::string>> aligns;
        bool packed = false;
    };

    // Removes attributes outside of `{...}` and collects alignment requests.
    static FieldAttributes stripAttributes(std::vector<Token>& stmt)
    {
        FieldAttributes attrs;
        std::vector<Token> out;
        for (std::size_t i = 0; i < stmt.size();)
        {
            const auto t = stmt[i].text;
            if (t == "{")
            {
                const std::size_t end = matchClose(stmt, i);
                out.insert(out.end(),
                           stmt.begin() + static_cast<std::ptrdiff_t>(i),
                           stmt.begin() + static_cast<std::ptrdiff_t>(end));
                i = end;
                continue;
            }
            const bool paren_attr = takesParenArgument(t) && t != "decltype" &&
                                    i + 1 < stmt.size() && stmt[i + 1].text == "(";
            if (t != "[[" && !paren_attr)
            {
                out.push_back(stmt[i++]);
                continue;
            }
            const std::size_t open = paren_attr ? i + 1 : i;
            const std::size_t end = matchClose(stmt, open);
            if (t == "alignas" || t == "_Alignas")
                attrs.aligns.push_back(texts(stmt, open + 1, end - 1));
            else
                for (std::size_t k = open + 1; k + 1 < end; ++k)
                {
                    if (stmt[k].text == "packed" || stmt[k].text == "__packed__")
                        attrs.packed = true;
                    if ((stmt[k].text == "aligned" || stmt[k].text == "__aligned__" ||
                         stmt[k].text == "align") &&
                        stmt[k + 1].text == "(")
                    {
                        const std::size_t e = matchClose(stmt, k + 1);
                        attrs.aligns.push_back(texts(stmt, k + 2, e - 1));
                        k = e - 1;
                    }
                }
            i = end;
        }
        stmt = std::move(out);
        return attrs;
    }

    static std::vector<std::string> texts(const std::vector<Token>& v,
                                          std::size_t from,
                                          std::size_t to)
    {
        std::vector<std::string> out;
        for (std::size_t i = from; i < to && i < v.size(); ++i)
            out.emplace_back(v[i].text);
        return out;
    }

    // Drops macro invocations that sit on their own line above a member:
    // `Q_OBJECT`, `UPROPERTY(EditAnywhere)`.
    static void stripLeadingMacros(std::vector<Token>& stmt)
    {
        while (stmt.size() >= 2 && stmt[0].is_id)
        {
            const auto name = stmt[0].text;
            const bool upper =
                name.size() > 1 &&
                std::none_of(name.begin(), name.end(), [](char c) { return c >= 'a' && c <= 'z'; });
            const std::size_t end = stmt[1].text == "(" ? matchClose(stmt, 1) : 1;
            if (!upper || end >= stmt.size() || !stmt[end].is_id ||
                stmt[end].line == stmt[end - 1].line)
                return;
            stmt.erase(stmt.begin(), stmt.begin() + static_cast<std::ptrdiff_t>(end));
        }
    }

    // ─── Classification ──────────────────────────────────────────────────

    void classifyStatement(std::vector<Token> stmt)
    {
        if (stmt.empty())
            return;
        const std::size_t start_line = stmt.front().line;

        // A type definition's body is Stage 2's business: only look at what
        // surrounds it.
        const bool is_type_decl = stmt[0].is_id && isTypeKeyword(stmt[0].text);

        // Detect `virtual` / `override` / `final` on a method.
        for (std::size_t k = 0; k < stmt.size() && !is_type_decl; ++k)
        {
            const Token& t = stmt[k];
            if (t.text == "{" || t.text == "=")
                break;
            if (t.is_id && (t.text == "virtual" || t.text == "override" || t.text == "final"))
            {
                if (!result_.is_polymorphic)
                {
                    result_.is_polymorphic = true;
                    result_.is_non_pod = true;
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

        const FieldAttributes attrs = stripAttributes(stmt);
        stripLeadingMacros(stmt);
        if (stmt.empty())
            return;

        // `static` may follow other specifiers: `inline static int x;`
        if (!is_type_decl)
        {
            for (const auto& t : stmt)
            {
                if (t.text == "(" || t.text == "=" || t.text == "{" || t.text == "<")
                    break;
                if (t.text == "static" || t.text == "thread_local")
                {
                    ++result_.static_fields_skipped;
                    return;
                }
            }
        }

        // Leading-keyword skips.
        if (stmt[0].is_id)
        {
            const auto t0 = stmt[0].text;
            if (t0 == "friend" || t0 == "using" || t0 == "typedef" || t0 == "static_assert" ||
                t0 == "_Static_assert")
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
        }

        // A nested type with a body, optionally followed by declarators.
        // Without one (`struct Node* next;`, `enum Color c;`) it is an
        // ordinary field whose type happens to use an elaborated name.
        if (isTypeKeyword(stmt[0].text) && handleNestedTypeStatement(stmt, attrs, start_line))
            return;

        // Detect destructor `~Name(...)` — first token is `~`
        if (stmt[0].text == "~")
        {
            noteSpecialMember(stmt);
            ++result_.methods_skipped;
            return;
        }

        // Detect a method: a parameter list before any initializer, not in a
        // template argument (`std::function<void(int)> cb;`).
        std::size_t paren_pos = stmt.size();
        int angle = 0;
        for (std::size_t k = 0; k < stmt.size(); ++k)
        {
            const auto t = stmt[k].text;
            if (t == "operator")
            {
                noteSpecialMember(stmt);
                ++result_.methods_skipped;
                return;
            }
            if (t == "=" || t == "{" || (t == "[" && angle <= 0))
                break; // initializer or array bound: any `(` there is an expression
            if (t == "<")
                ++angle;
            else if (t == ">")
                --angle;
            else if (t == "(" && angle <= 0 && (k == 0 || stmt[k - 1].text != "decltype"))
            {
                paren_pos = k;
                break;
            }
        }
        if (paren_pos != stmt.size() && !isFunctionPointerPattern(stmt, paren_pos))
        {
            noteSpecialMember(stmt);
            ++result_.methods_skipped;
            return;
        }

        if (stmt[0].text == "auto" || stmt[0].text == "decltype")
        {
            result_.has_unmodeled_field = true;
            if (!result_.has_unsupported_feature)
            {
                result_.has_unsupported_feature = true;
                pushWarn(core::diag::UNSUPPORTED_FEATURE,
                         "auto/decltype field type not modeled in v1.0",
                         start_line);
            }
            return;
        }

        // It's a field declaration (regular, fn-ptr, or bitfield).
        parseFieldStatement(stmt, attrs, start_line);
    }

    // User-declared constructors, copy assignment and non-defaulted
    // destructors make a class non-POD.
    void noteSpecialMember(const std::vector<Token>& stmt)
    {
        const bool defaulted =
            stmt.size() >= 2 && stmt[stmt.size() - 2].text == "=" && stmt.back().text == "default";
        for (std::size_t k = 0; k + 1 < stmt.size(); ++k)
        {
            if (stmt[k].text == "(")
                return;
            if (stmt[k].text == "~" && !defaulted)
                result_.is_non_pod = true;
            if (stmt[k].text == "operator" && stmt[k + 1].text == "=" && k + 2 < stmt.size() &&
                stmt[k + 2].text == "(" && !defaulted)
                result_.is_non_pod = true;
            if (stmt[k].text == scope_.name && stmt[k + 1].text == "(" && !defaulted)
                result_.is_non_pod = true;
        }
    }

    // ─── Function-pointer pattern recognition (ADR-0010 Q1) ──────────────

    static bool isFunctionPointerPattern(const std::vector<Token>& stmt, std::size_t paren_pos)
    {
        // <base-type-tokens> ( * <id> ) ( <args> )     function pointer
        // <base-type-tokens> ( * <id> [N] ) ( <args> ) array of them
        // <base-type-tokens> ( Class :: * <id> ) ...   pointer to member
        // <base-type-tokens> ( * <id> ) [N]            pointer to array
        if (paren_pos == 0)
            return false;
        std::size_t k = paren_pos + 1;
        while (k + 1 < stmt.size() && stmt[k].is_id && stmt[k + 1].text == "::")
            k += 2;
        if (k >= stmt.size() || (stmt[k].text != "*" && stmt[k].text != "&" && stmt[k].text != "^"))
            return false;
        const std::size_t end = matchClose(stmt, paren_pos);
        return end < stmt.size() && (stmt[end].text == "(" || stmt[end].text == "[");
    }

    // ─── Nested type handling (Q3) ───────────────────────────────────────

    // Returns false when the statement has no type body and must be parsed as a
    // regular field or method.
    bool handleNestedTypeStatement(const std::vector<Token>& stmt,
                                   const FieldAttributes& attrs,
                                   std::size_t start_line)
    {
        // Statement layout possibilities:
        //   struct Inner { ... };                          nested type, no field
        //   struct Inner { ... } inner;                    nested type + 1 field
        //   struct Inner { ... } a, b;                     nested type + multi-decl
        //   struct { ... } anon_field;                     unnamed type + field
        //   union { ... };                                 anonymous union member
        //
        // Stage 2 has already emitted the nested ScopeInfo. Stage 3's job is to
        // recognize the trailing field(s) and emit them with the inner type.
        std::string name;
        std::size_t k = 1;
        for (; k < stmt.size() && stmt[k].text != "{"; ++k)
        {
            const auto t = stmt[k].text;
            if (t == "(" || t == "*" || t == "&" || t == "[" || t == "=" || t == ",")
                return false;
            if (t == ":")
            {
                // Base list or underlying type; a bitfield has no body.
                while (k < stmt.size() && stmt[k].text != "{")
                    ++k;
                break;
            }
            if (stmt[k].is_id && t != "final" && !isTypeKeyword(t))
                name = std::string(t);
        }
        if (k >= stmt.size())
            return false;

        const std::size_t body_close = matchClose(stmt, k);
        const std::vector<Token> rest(stmt.begin() + static_cast<std::ptrdiff_t>(body_close),
                                      stmt.end());

        if (stmt[0].text == "enum")
        {
            if (!rest.empty())
                parseDeclaratorList({ name.empty() ? "int" : name }, rest, attrs, start_line);
            return true;
        }

        const bool unnamed = name.empty();
        const std::string display = std::string(stmt[0].text) + " {...}";
        if (unnamed)
            name = anonymousTypeKey(body_offset_ + stmt[k].pos);

        // The IN_FILE_CASCADE_USED info diagnostic is emitted by Stage 4
        // (resolve_stage) when cascade lookup actually fires — ADR-0003
        // requires "at most once per struct", and Stage 4 is the authoritative
        // source. Stage 3 simply parses the trailing declarator(s).
        if (!rest.empty())
        {
            parseDeclaratorList(
                { name }, rest, attrs, start_line, false, "", unnamed ? display : "");
        }
        else if (unnamed)
        {
            // Members of an anonymous struct/union live directly in the parent.
            ParsedField field;
            field.name = "<anonymous " + std::string(stmt[0].text) + ">";
            for (const auto& f : result_.fields)
                if (f.name == field.name)
                {
                    field.name = "<anonymous " + std::string(stmt[0].text) + " @" +
                                 std::to_string(start_line) + ">";
                    break;
                }
            field.base_type_tokens = { name };
            field.type_text = display;
            field.align_exprs = attrs.aligns;
            field.source_line = start_line;
            field.source_end_line = end_line_;
            field.original_index = result_.fields.size() + result_.bitfields.size();
            result_.fields.push_back(std::move(field));
        }
        return true;
    }

    // ─── Field statement parser ──────────────────────────────────────────

    // Human-readable spelling: `std::map<int, Foo>`.
    static std::string prettyType(const std::vector<std::string>& toks)
    {
        std::string out;
        for (const auto& t : toks)
        {
            const bool word = isIdCont(static_cast<unsigned char>(t[0]));
            if (word && !out.empty() &&
                (isIdCont(static_cast<unsigned char>(out.back())) || out.back() == ','))
                out += ' ';
            out += t;
        }
        return out;
    }

    static bool isBuiltinTypeWord(std::string_view t)
    {
        return t == "int" || t == "char" || t == "short" || t == "long" || t == "signed" ||
               t == "unsigned" || t == "bool" || t == "_Bool";
    }

    void parseFieldStatement(const std::vector<Token>& stmt,
                             const FieldAttributes& attrs,
                             std::size_t start_line)
    {
        // Strip leading qualifiers (const/volatile/mutable).
        std::vector<Token> work;
        work.reserve(stmt.size());
        for (const auto& t : stmt)
        {
            if (t.is_id && (t.text == "const" || t.text == "volatile" || t.text == "mutable" ||
                            t.text == "typename" || t.text == "inline" || t.text == "constexpr" ||
                            t.text == "__extension__" || isTypeKeyword(t.text)))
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
            declarator_tokens.front().text == "{" || declarator_tokens.front().text == ":")
        {
            // Unnamed bitfield: `int : 3;` / `uint32_t : 0;`
            const bool unnamed_bitfield =
                !declarator_tokens.empty() && declarator_tokens.front().text == ":" &&
                !base_tokens.empty() &&
                (base_tokens.size() == 1 || isBuiltinTypeWord(base_tokens.back()));

            // The last accumulated identifier is the field name.
            if (!base_tokens.empty() && !unnamed_bitfield)
            {
                first_name = base_tokens.back();
                base_tokens.pop_back();
                first_is_name = true;
            }
        }

        if (base_tokens.empty())
        {
            // `struct Fwd;` declares nothing; anything else is a member we
            // failed to understand.
            if (!isTypeKeyword(stmt[0].text))
                result_.has_unmodeled_field = true;
            return;
        }

        parseDeclaratorList(
            base_tokens, declarator_tokens, attrs, start_line, first_is_name, first_name);
    }

    // Variant entry: when the first declarator's name is already known (from
    // base-type accumulation collapsing onto the name).
    void parseDeclaratorList(const std::vector<std::string>& base_tokens,
                             const std::vector<Token>& decl_tokens,
                             const FieldAttributes& attrs,
                             std::size_t start_line,
                             bool first_decl_inline_name = false,
                             const std::string& first_inline_name = "",
                             const std::string& display_type = "")
    {
        // Split decl_tokens on top-level commas (commas not inside (), [], <>).
        std::vector<std::vector<Token>> declarators;
        std::vector<Token> current;
        int depth_paren = 0, depth_brk = 0, depth_ang = 0;

        for (const auto& t : decl_tokens)
        {
            if (t.text == "(" || t.text == "{")
                ++depth_paren;
            else if (t.text == ")" || t.text == "}")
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
            field.source_end_line = end_line_;
            field.align_exprs = attrs.aligns;
            field.is_field_packed = attrs.packed;
            // original_index counts ALL declarations (regular + bitfield) so the
            // pipeline can reconstruct true declaration order when merging both lists.
            field.original_index = result_.fields.size() + result_.bitfields.size();

            const bool inline_name = first_decl_inline_name && idx == 0;
            parseSingleDeclarator(
                declarators[idx], field, inline_name ? first_inline_name : std::string{});

            field.type_text = display_type.empty() ? prettyType(base_tokens) : display_type;
            if (field.is_function_pointer)
                field.type_text += " (*)(...)";
            else if (field.is_pointer)
                field.type_text += "*";
            else if (field.is_reference)
                field.type_text += "&";
            for (std::size_t i = 0; i < field.array_dims.size(); ++i)
                field.type_text +=
                    "[" +
                    (field.array_dim_exprs[i].empty()
                         ? (field.is_flexible_array ? "" : std::to_string(field.array_dims[i]))
                         : prettyType(field.array_dim_exprs[i])) +
                    "]";
            const bool has_initializer =
                std::any_of(declarators[idx].begin(),
                            declarators[idx].end(),
                            [](const Token& t) { return t.text == "=" || t.text == "{"; });
            if (private_section_ || field.is_reference || has_initializer)
                result_.is_non_pod = true;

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
            else
                result_.has_unmodeled_field = true;
        }
    }

    void parseSingleDeclarator(const std::vector<Token>& d,
                               ParsedField& field,
                               std::string preassigned_name)
    {
        std::size_t k = 0;

        // `(*name)(args)`, `(*name[4])(args)`, `(Class::*name)(args)`, `(*name)[4]`
        if (preassigned_name.empty() && !d.empty() && d[0].text == "(")
        {
            field.is_pointer = true;
            k = 1;
            bool member = false;
            while (k + 1 < d.size() && d[k].is_id && d[k + 1].text == "::")
            {
                member = true;
                k += 2;
            }
            while (k < d.size() && (!d[k].is_id || d[k].text == "const") && d[k].text != ")")
                ++k;
            if (k < d.size() && d[k].is_id)
                field.name = std::string(d[k++].text);
            parseArraySuffix(d, k, field);
            const std::size_t end = matchClose(d, 0);
            field.is_function_pointer = end < d.size() && d[end].text == "(";
            field.is_member_fn_pointer = member && field.is_function_pointer;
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
            if (t.is_id && (t.text == "const" || t.text == "volatile" || t.text == "restrict" ||
                            t.text == "__restrict" || t.text == "__restrict__"))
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

        parseArraySuffix(d, k, field);

        // Bitfield: ` : <N>`
        if (k < d.size() && d[k].text == ":")
        {
            ++k;
            std::vector<std::string> expr;
            while (k < d.size() && d[k].text != "=" && d[k].text != "{")
                expr.emplace_back(d[k++].text);
            field.is_bitfield = true;
            const auto width = expr.size() == 1 ? parseIntLiteral(expr[0]) : std::nullopt;
            if (width)
                field.bitfield_width = static_cast<std::size_t>(*width);
            else
                field.bitfield_width_expr = std::move(expr);
        }

        // Initializer (`= expr` or `{expr}`) — ignored. Already consumed at split level.
    }

    // Array suffix(es): [N][M]...
    static void parseArraySuffix(const std::vector<Token>& d, std::size_t& k, ParsedField& field)
    {
        while (k < d.size() && d[k].text == "[")
        {
            const std::size_t end = matchClose(d, k);
            std::vector<std::string> expr = texts(d, k + 1, end - 1);
            const auto dim = expr.size() == 1 ? parseIntLiteral(expr[0]) : std::nullopt;
            if (expr.empty() || (dim && *dim == 0))
                field.is_flexible_array = true;
            if (dim || expr.empty())
                expr.clear();
            field.array_dims.push_back(dim ? static_cast<std::size_t>(*dim) : 0);
            field.array_dim_exprs.push_back(std::move(expr));
            k = end;
        }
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
