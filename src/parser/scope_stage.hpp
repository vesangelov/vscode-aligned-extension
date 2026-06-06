#pragma once

#include "core/analysis_result.hpp"
#include "core/diagnostic.hpp"
#include "core/types.hpp"

#include "parser/tokenizer.hpp"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Stage 2 of the lightweight parser — scope discovery + typedef pre-pass.
// Spec: ADR-0010 §"Stage 2: Scope discovery — rules".
//
// Walks Stage 1's clean source (with comments and literal bodies wiped),
// recognizes struct/class/union scopes, namespaces, typedefs, packing,
// and preprocessor presence inside scope bodies. Produces a flat list of
// scopes with byte ranges that Stage 3 (field classification) consumes.

namespace core::parser
{

// One entry per name in a class's base specifier list. v1.x models only the
// single-non-virtual case; the other flags exist so we can recognise (and
// politely refuse) the multi/virtual cases that ADR-0012 defers to v2.0.
struct BaseClassRef
{
    std::string name;        // base class identifier as written (unqualified)
    bool is_virtual = false; // true for `: virtual public Base`
};

struct ScopeInfo
{
    enum class Kind : std::uint8_t
    {
        Struct,
        Class,
        Union
    };

    std::string name;           // empty if anonymous
    std::string qualified_name; // "ns::Outer::Inner" form (empty if anonymous)
    Kind kind = Kind::Struct;
    bool is_anonymous = false;
    bool has_inheritance = false; // !bases.empty(); kept for back-compat
    bool is_pragma_packed = false;
    bool is_attribute_packed = false;
    std::size_t pack_n = 0; // effective pack cap: 0 = unset, >0 = min(field_align, pack_n)
    bool has_preprocessor_in_body = false;

    std::vector<BaseClassRef> bases; // parsed base class list (v1.x ADR-0012)

    std::size_t source_line = 0; // 1-based line of opening keyword
    std::size_t body_start = 0;  // byte offset of `{`
    std::size_t body_end = 0;    // byte offset of matching `}`

    int parent_index = -1; // index in scopes[] of enclosing class scope
};

struct UnresolvableTypedef
{
    std::string name;
    std::string source_text; // joined type tokens — for diagnostic context
};

struct ScopeResult
{
    std::vector<ScopeInfo> scopes;
    std::map<std::string, PrimitiveType> typedefs;
    std::vector<UnresolvableTypedef> unresolvable_typedefs;
};

namespace detail
{

inline std::optional<PrimitiveType> recognizePrimitiveType(const std::vector<std::string>& toks)
{
    if (toks.empty())
        return std::nullopt;

    std::string combined;
    for (std::size_t k = 0; k < toks.size(); ++k)
    {
        if (k > 0)
            combined += ' ';
        combined += toks[k];
    }

    static const std::map<std::string, PrimitiveType> table = {
        { "bool", PrimitiveType::BOOL },
        { "char", PrimitiveType::CHAR },
        { "signed char", PrimitiveType::CHAR },
        { "unsigned char", PrimitiveType::UCHAR },
        { "short", PrimitiveType::SHORT },
        { "signed short", PrimitiveType::SHORT },
        { "short int", PrimitiveType::SHORT },
        { "signed short int", PrimitiveType::SHORT },
        { "unsigned short", PrimitiveType::USHORT },
        { "unsigned short int", PrimitiveType::USHORT },
        { "int", PrimitiveType::INT },
        { "signed", PrimitiveType::INT },
        { "signed int", PrimitiveType::INT },
        { "unsigned", PrimitiveType::UINT },
        { "unsigned int", PrimitiveType::UINT },
        { "long", PrimitiveType::LONG },
        { "long int", PrimitiveType::LONG },
        { "signed long", PrimitiveType::LONG },
        { "signed long int", PrimitiveType::LONG },
        { "unsigned long", PrimitiveType::ULONG },
        { "unsigned long int", PrimitiveType::ULONG },
        { "long long", PrimitiveType::LONGLONG },
        { "long long int", PrimitiveType::LONGLONG },
        { "signed long long", PrimitiveType::LONGLONG },
        { "unsigned long long", PrimitiveType::ULONGLONG },
        { "float", PrimitiveType::FLOAT },
        { "double", PrimitiveType::DOUBLE },
        { "long double", PrimitiveType::LONG_DOUBLE },
        { "int8_t", PrimitiveType::INT8 },
        { "uint8_t", PrimitiveType::UINT8 },
        { "int16_t", PrimitiveType::INT16 },
        { "uint16_t", PrimitiveType::UINT16 },
        { "int32_t", PrimitiveType::INT32 },
        { "uint32_t", PrimitiveType::UINT32 },
        { "int64_t", PrimitiveType::INT64 },
        { "uint64_t", PrimitiveType::UINT64 },
        { "size_t", PrimitiveType::SIZE_T },
        { "ptrdiff_t", PrimitiveType::PTRDIFF_T },
        { "std :: size_t", PrimitiveType::SIZE_T },
        { "std :: ptrdiff_t", PrimitiveType::PTRDIFF_T },
        { "std :: int8_t", PrimitiveType::INT8 },
        { "std :: uint8_t", PrimitiveType::UINT8 },
        { "std :: int16_t", PrimitiveType::INT16 },
        { "std :: uint16_t", PrimitiveType::UINT16 },
        { "std :: int32_t", PrimitiveType::INT32 },
        { "std :: uint32_t", PrimitiveType::UINT32 },
        { "std :: int64_t", PrimitiveType::INT64 },
        { "std :: uint64_t", PrimitiveType::UINT64 },
    };

    auto it = table.find(combined);
    if (it != table.end())
        return it->second;

    // Try variant with `::` joined (in case tokens were ["std", "::", "int8_t"]
    // joined as "std :: int8_t" which matches above; this branch is a no-op
    // safety net for future extensions).
    return std::nullopt;
}

class Parser
{
public:
    Parser(std::string_view source, const std::string& filename, core::AnalysisResult& diagnostics)
        : tokens_(tokenize(source)), filename_(filename), diagnostics_(diagnostics)
    {
    }

    Parser(const Parser&) = delete;
    Parser(Parser&&) = delete;
    Parser& operator=(const Parser&) = delete;
    Parser& operator=(Parser&&) = delete;

    ScopeResult run()
    {
        parseTopLevel();
        return std::move(result_);
    }

private:
    struct BlockEntry
    {
        enum class Kind
        {
            Namespace,
            Class
        };
        Kind kind;
        std::string name;
        int scope_index = -1; // valid for Class
    };

    const std::vector<Token> tokens_;
    const std::string& filename_;
    core::AnalysisResult& diagnostics_;
    ScopeResult result_;
    std::size_t pos_ = 0;
    std::vector<std::string> namespace_stack_;
    std::vector<BlockEntry> block_stack_;
    std::size_t pragma_pack_n_ = 0; // 0 = off; N = active pack(N) value

    // ─── Token helpers ──────────────────────────────────────────────────────

    bool atEnd() const
    {
        return pos_ >= tokens_.size();
    }
    const Token& peek(std::size_t ahead = 0) const
    {
        return tokens_[pos_ + ahead];
    }
    bool peekIs(std::string_view text) const
    {
        return !atEnd() && peek().text == text;
    }
    bool peekAheadIs(std::size_t ahead, std::string_view text) const
    {
        return pos_ + ahead < tokens_.size() && tokens_[pos_ + ahead].text == text;
    }
    void advance()
    {
        ++pos_;
    }

    // ─── Diagnostic helper ─────────────────────────────────────────────────

    void emitWarn(std::string_view code,
                  std::string msg,
                  std::size_t line,
                  std::optional<std::string> struct_name = std::nullopt)
    {
        core::Diagnostic d;
        d.code = std::string(code);
        d.severity = core::Severity::Warning;
        d.message = std::move(msg);
        d.location.file = filename_;
        d.location.line = line;
        d.struct_name = std::move(struct_name);
        diagnostics_.warnings.push_back(std::move(d));
    }

    // ─── Scope helpers ──────────────────────────────────────────────────────

    std::string buildQualifiedName(const std::string& name) const
    {
        // Find innermost class scope as parent
        std::string parent_qual;
        for (auto it = block_stack_.rbegin(); it != block_stack_.rend(); ++it)
        {
            if (it->kind == BlockEntry::Kind::Class)
            {
                parent_qual =
                    result_.scopes[static_cast<std::size_t>(it->scope_index)].qualified_name;
                break;
            }
        }
        // No parent class → build from namespace_stack
        if (parent_qual.empty())
        {
            for (const auto& ns : namespace_stack_)
            {
                if (ns.empty())
                    continue;
                if (!parent_qual.empty())
                    parent_qual += "::";
                parent_qual += ns;
            }
        }
        if (parent_qual.empty())
            return name;
        return parent_qual + "::" + name;
    }

    int currentParentIndex() const
    {
        for (auto it = block_stack_.rbegin(); it != block_stack_.rend(); ++it)
            if (it->kind == BlockEntry::Kind::Class)
                return it->scope_index;
        return -1;
    }

    // ─── Generic skipping ──────────────────────────────────────────────────

    void skipBalancedBlock()
    {
        // peek().text == "{"
        advance();
        int depth = 1;
        while (!atEnd() && depth > 0)
        {
            if (peek().text == "{")
                ++depth;
            else if (peek().text == "}")
                --depth;
            advance();
        }
    }

    void skipToEndOfStatement()
    {
        while (!atEnd())
        {
            const auto t = peek().text;
            if (t == ";")
            {
                advance();
                return;
            }
            if (t == "{")
            {
                skipBalancedBlock();
                continue;
            }
            if (t == "}")
                return;
            advance();
        }
    }

    void skipPreprocessorLine()
    {
        // peek().text == "#" at line start
        const std::size_t this_line = peek().line;
        while (!atEnd() && peek().line == this_line)
            advance();
    }

    // ─── Attribute packed detection ────────────────────────────────────────

    // Consumes the attribute under the cursor. Returns true if it was a
    // packed-style attribute. Caller must verify the cursor is at `[[` or
    // `__attribute__` before calling.
    bool consumeCxxAttributeAndCheckPacked()
    {
        // peek().text == "[["
        advance();
        bool is_packed = false;
        int depth = 1;
        while (!atEnd() && depth > 0)
        {
            if (peek().text == "[[")
                ++depth;
            else if (peek().text == "]]")
                --depth;
            else if (peek().is_id && peek().text == "packed")
                is_packed = true;
            if (depth > 0)
                advance();
        }
        if (!atEnd() && peek().text == "]]")
            advance();
        return is_packed;
    }

    bool consumeGccAttributeAndCheckPacked()
    {
        // peek().text == "__attribute__"
        advance();
        if (atEnd() || peek().text != "(")
            return false;
        advance();
        bool is_packed = false;
        int depth = 1;
        while (!atEnd() && depth > 0)
        {
            if (peek().text == "(")
                ++depth;
            else if (peek().text == ")")
                --depth;
            else if (peek().is_id && peek().text == "packed")
                is_packed = true;
            if (depth > 0)
                advance();
        }
        if (!atEnd() && peek().text == ")")
            advance();
        return is_packed;
    }

    // ─── Pragma pack handler ───────────────────────────────────────────────

    void handlePragmaPack()
    {
        // We've consumed `#`, `pragma`, `pack`. Now `(...)` follows.
        if (atEnd() || peek().text != "(")
            return;
        advance(); // consume `(`

        if (atEnd())
            return;

        if (peek().text == ")")
        {
            pragma_pack_n_ = 0; // #pragma pack() — restore default
            advance();
            return;
        }
        if (peek().is_id && peek().text == "pop")
        {
            pragma_pack_n_ = 0; // #pragma pack(pop) — restore default
            while (!atEnd() && peek().text != ")")
                advance();
            if (!atEnd())
                advance();
            return;
        }

        // pack(N) or pack(push, N) — skip optional "push," then read N.
        if (peek().is_id && peek().text == "push")
        {
            advance(); // consume "push"
            if (!atEnd() && peek().text == ",")
                advance(); // consume ","
        }

        std::size_t n = 1; // conservative fallback if N is missing / unparseable
        if (!atEnd() && peek().is_num)
        {
            try
            {
                n = std::stoul(std::string(peek().text));
            }
            catch (...)
            {
                n = 1;
            }
            advance();
        }
        pragma_pack_n_ = (n > 0) ? n : 1;

        while (!atEnd() && peek().text != ")")
            advance();
        if (!atEnd())
            advance();
    }

    // ─── Preprocessor dispatcher ───────────────────────────────────────────

    void parsePreprocessor()
    {
        // peek().text == "#" at line start
        const std::size_t this_line = peek().line;
        advance();

        if (!atEnd() && peek().is_id && peek().text == "pragma" && peek().line == this_line)
        {
            advance();
            if (!atEnd() && peek().is_id && peek().text == "pack" && peek().line == this_line)
            {
                advance();
                handlePragmaPack();
                // Skip rest of line in case of trailing tokens
                while (!atEnd() && peek().line == this_line)
                    advance();
                return;
            }
        }

        // Default — consume to end of line
        while (!atEnd() && peek().line == this_line)
            advance();
    }

    // ─── Typedef/using parsing ─────────────────────────────────────────────

    void parseTypedef()
    {
        advance(); // consume 'typedef'

        std::vector<std::string> type_tokens;
        while (!atEnd() && peek().text != ";" && peek().text != "{")
        {
            // The last identifier-before-`;` is the alias name.
            if (peek().is_id && pos_ + 1 < tokens_.size() && tokens_[pos_ + 1].text == ";")
            {
                std::string alias_name(peek().text);
                advance(); // consume name
                advance(); // consume ;

                if (auto p = recognizePrimitiveType(type_tokens))
                {
                    result_.typedefs[alias_name] = *p;
                }
                else
                {
                    std::string joined;
                    for (std::size_t k = 0; k < type_tokens.size(); ++k)
                    {
                        if (k > 0)
                            joined += ' ';
                        joined += type_tokens[k];
                    }
                    result_.unresolvable_typedefs.push_back({ alias_name, joined });
                }
                return;
            }
            type_tokens.emplace_back(peek().text);
            advance();
        }

        // Malformed or complex — skip
        if (!atEnd() && peek().text == ";")
            advance();
    }

    void parseUsingDecl()
    {
        advance(); // consume 'using'

        if (!atEnd() && peek().is_id && peek().text == "namespace")
        {
            // using namespace foo; — skip
            skipToEndOfStatement();
            return;
        }

        if (!atEnd() && peek().is_id)
        {
            std::string alias_name(peek().text);
            const std::size_t saved_pos = pos_;
            advance(); // consume name

            // Check for `=` (alias declaration)
            if (!atEnd() && peek().text == "=")
            {
                advance();
                std::vector<std::string> type_tokens;
                while (!atEnd() && peek().text != ";")
                {
                    type_tokens.emplace_back(peek().text);
                    advance();
                }
                if (!atEnd())
                    advance(); // consume ;

                if (auto p = recognizePrimitiveType(type_tokens))
                {
                    result_.typedefs[alias_name] = *p;
                }
                else
                {
                    std::string joined;
                    for (std::size_t k = 0; k < type_tokens.size(); ++k)
                    {
                        if (k > 0)
                            joined += ' ';
                        joined += type_tokens[k];
                    }
                    result_.unresolvable_typedefs.push_back({ alias_name, joined });
                }
                return;
            }

            // Just `using foo;` or `using foo::bar;` — using-declaration.
            pos_ = saved_pos;
            skipToEndOfStatement();
            return;
        }

        skipToEndOfStatement();
    }

    // ─── Namespace ─────────────────────────────────────────────────────────

    void parseNamespaceDecl()
    {
        advance(); // consume 'namespace'

        // Optional `inline`
        if (!atEnd() && peek().is_id && peek().text == "inline")
            advance();

        // Capture name (possibly qualified: foo::bar)
        std::string name;
        while (!atEnd() && peek().is_id)
        {
            if (!name.empty())
                name += "::";
            name += std::string(peek().text);
            advance();
            if (!atEnd() && peek().text == "::")
            {
                advance();
                continue;
            }
            break;
        }

        // Skip until `{`, `;`, or `=` (alias)
        while (!atEnd() && peek().text != "{" && peek().text != ";" && peek().text != "=")
            advance();

        if (atEnd())
            return;
        if (peek().text != "{")
        {
            // alias or forward decl — skip
            skipToEndOfStatement();
            return;
        }

        advance(); // consume {
        namespace_stack_.push_back(name);
        block_stack_.push_back({ BlockEntry::Kind::Namespace, name, -1 });

        parseTopLevel();

        if (!atEnd() && peek().text == "}")
            advance();
        namespace_stack_.pop_back();
        block_stack_.pop_back();
    }

    // ─── Class / struct / union ────────────────────────────────────────────

    void parseClassLikeDecl(bool already_packed_attr)
    {
        // peek() is "struct"/"class"/"union"
        const std::string_view kw = peek().text;
        const ScopeInfo::Kind kind = (kw == "struct")  ? ScopeInfo::Kind::Struct
                                     : (kw == "class") ? ScopeInfo::Kind::Class
                                                       : ScopeInfo::Kind::Union;
        const std::size_t kw_line = peek().line;
        advance();

        // Attributes after keyword
        bool packed_attr = already_packed_attr;
        while (!atEnd())
        {
            if (peek().text == "[[")
            {
                if (consumeCxxAttributeAndCheckPacked())
                    packed_attr = true;
                continue;
            }
            if (peek().text == "__attribute__")
            {
                if (consumeGccAttributeAndCheckPacked())
                    packed_attr = true;
                continue;
            }
            break;
        }

        // Optional name
        std::string name;
        if (!atEnd() && peek().is_id)
        {
            // Reject reserved keywords that aren't class names
            const auto t = peek().text;
            if (t != "final" && t != "explicit")
            {
                name = std::string(t);
                advance();
            }
        }

        bool has_inheritance = false;
        std::vector<BaseClassRef> bases;
        if (!atEnd() && peek().text == ":")
        {
            has_inheritance = true;
            advance(); // consume ':'

            // Parse comma-separated base specifiers up to '{' or ';'.
            // Each base looks like: [virtual] [access] [virtual] Qualified::Name
            // We capture the last identifier of the qualified name and an
            // `is_virtual` flag if `virtual` appears anywhere before the name.
            while (!atEnd() && peek().text != "{" && peek().text != ";")
            {
                BaseClassRef ref;
                std::string last_id;
                int template_depth = 0;
                while (!atEnd() && peek().text != "," && peek().text != "{" && peek().text != ";")
                {
                    const auto& t = peek();
                    // Track template-arg nesting so a `,` inside `<...>` doesn't
                    // split the base list (e.g., `: public Container<int, 4>`).
                    if (t.text == "<")
                        ++template_depth;
                    else if (t.text == ">" && template_depth > 0)
                        --template_depth;
                    else if (template_depth == 0 && t.is_id)
                    {
                        if (t.text == "virtual")
                            ref.is_virtual = true;
                        else if (t.text != "public" && t.text != "protected" && t.text != "private")
                            last_id = std::string(t.text);
                    }
                    advance();
                    if (template_depth == 0 && !atEnd() && peek().text == ",")
                        break;
                }
                if (!last_id.empty())
                {
                    ref.name = std::move(last_id);
                    bases.push_back(std::move(ref));
                }
                if (!atEnd() && peek().text == ",")
                    advance(); // consume ',' and parse next base
            }
        }

        if (atEnd())
            return;

        if (peek().text == ";")
        {
            // Forward declaration — silently skipped per ADR-0010 row 1.
            advance();
            return;
        }

        if (peek().text != "{")
        {
            // Unrecognized — skip statement
            skipToEndOfStatement();
            return;
        }

        // Open scope — emit ScopeInfo (or warn-and-skip)
        const std::size_t body_start = peek().pos;
        advance(); // consume {

        // Anonymous handling
        const bool is_anon = name.empty();

        if (is_anon)
        {
            emitWarn(core::diag::ANONYMOUS_STRUCT, "Anonymous struct/union skipped", kw_line);
            skipBalancedBlock_RestOfBody();
            return;
        }

        ScopeInfo info;
        info.kind = kind;
        info.name = name;
        info.qualified_name = buildQualifiedName(name);
        info.is_anonymous = false;
        info.has_inheritance = has_inheritance;
        info.bases = std::move(bases);
        info.is_pragma_packed = (pragma_pack_n_ > 0);
        info.is_attribute_packed = packed_attr;
        if (pragma_pack_n_ > 0)
            info.pack_n = pragma_pack_n_;
        if (packed_attr)
            info.pack_n = 1; // __attribute__((packed)) == pack(1)
        info.source_line = kw_line;
        info.body_start = body_start;
        info.parent_index = currentParentIndex();

        // Inheritance diagnostics are emitted by the pipeline (it has the
        // cascade lookup needed to differentiate "modeled" from
        // "unresolvable" from "multi/virtual-unsupported").
        if (info.is_pragma_packed)
            emitWarn(core::diag::PRAGMA_PACK_DETECTED,
                     "Struct '" + name + "' uses #pragma pack(" + std::to_string(info.pack_n) +
                         "); layout modeled, reordering suppressed",
                     kw_line,
                     name);
        if (info.is_attribute_packed)
            emitWarn(core::diag::PACKED_ATTRIBUTE_DETECTED,
                     "Struct '" + name +
                         "' has packed attribute; layout modeled, reordering suppressed",
                     kw_line,
                     name);

        const int scope_idx = static_cast<int>(result_.scopes.size());
        result_.scopes.push_back(info);
        block_stack_.push_back({ BlockEntry::Kind::Class, name, scope_idx });

        parseScopeBody(scope_idx);

        if (!atEnd() && peek().text == "}")
        {
            result_.scopes[static_cast<std::size_t>(scope_idx)].body_end = peek().pos;
            advance();
        }
        block_stack_.pop_back();

        // Consume optional trailing instance name(s) and `;`
        // (e.g., `struct Inner { ... } inner;` — Stage 3 reprocesses the
        // body to find the field.)
        skipToEndOfStatement();
    }

    // Skip the rest of a class body when we've decided not to model it
    // (anonymous, named union, etc.). We've already consumed the opening `{`.
    void skipBalancedBlock_RestOfBody()
    {
        int depth = 1;
        while (!atEnd() && depth > 0)
        {
            if (peek().text == "{")
                ++depth;
            else if (peek().text == "}")
                --depth;
            advance();
        }
        // Also consume optional trailing instance + `;`
        skipToEndOfStatement();
    }

    // ─── Body parsing (inside a class) ─────────────────────────────────────

    void parseScopeBody(int scope_index)
    {
        while (!atEnd() && peek().text != "}")
        {
            // Preprocessor directive at line start
            if (peek().at_line_start && peek().text == "#")
            {
                result_.scopes[static_cast<std::size_t>(scope_index)].has_preprocessor_in_body =
                    true;
                parsePreprocessor();
                continue;
            }

            // Nested class/struct/union — collect attributes that may apply
            if (peek().is_id)
            {
                const auto t = peek().text;
                if (t == "struct" || t == "class" || t == "union")
                {
                    parseClassLikeDecl(/*already_packed_attr=*/false);
                    continue;
                }
            }

            // Recognize attributes preceding a nested class
            if (peek().text == "[[" || peek().text == "__attribute__")
            {
                bool packed = false;
                if (peek().text == "[[")
                    packed = consumeCxxAttributeAndCheckPacked();
                else
                    packed = consumeGccAttributeAndCheckPacked();

                if (!atEnd() && peek().is_id)
                {
                    const auto t = peek().text;
                    if (t == "struct" || t == "class" || t == "union")
                    {
                        parseClassLikeDecl(packed);
                        continue;
                    }
                }
                continue;
            }

            // Function bodies, init lists, etc. — skip
            if (peek().text == "{")
            {
                skipBalancedBlock();
                continue;
            }

            advance();
        }
    }

    // ─── Top-level (file scope and namespace bodies) ───────────────────────

    void parseTopLevel()
    {
        bool pending_packed_attr = false;

        while (!atEnd() && peek().text != "}")
        {
            // Preprocessor at line start
            if (peek().at_line_start && peek().text == "#")
            {
                parsePreprocessor();
                continue;
            }

            if (peek().is_id)
            {
                const auto t = peek().text;

                if (t == "namespace")
                {
                    pending_packed_attr = false;
                    parseNamespaceDecl();
                    continue;
                }
                if (t == "typedef")
                {
                    pending_packed_attr = false;
                    parseTypedef();
                    continue;
                }
                if (t == "using")
                {
                    pending_packed_attr = false;
                    parseUsingDecl();
                    continue;
                }
                if (t == "template")
                {
                    pending_packed_attr = false;
                    skipTemplateDecl();
                    continue;
                }
                if (t == "struct" || t == "class" || t == "union")
                {
                    parseClassLikeDecl(pending_packed_attr);
                    pending_packed_attr = false;
                    continue;
                }
                if (t == "extern")
                {
                    advance();
                    // Optional language-linkage string literal (e.g., `"C"`).
                    // After Stage 1 the body is wiped, but the quotes remain;
                    // before Stage 1 the chars are intact. Either way, just
                    // walk past matched `"` ... `"`.
                    if (!atEnd() && peek().text == "\"")
                    {
                        advance();
                        while (!atEnd() && peek().text != "\"")
                            advance();
                        if (!atEnd())
                            advance();
                    }
                    // `extern <lang> { ... }` — descend transparently so that
                    // structs inside the block are discovered at this scope's
                    // namespace level.
                    if (!atEnd() && peek().text == "{")
                    {
                        advance();
                        parseTopLevel();
                        if (!atEnd() && peek().text == "}")
                            advance();
                    }
                    pending_packed_attr = false;
                    continue;
                }
            }

            // Attribute that might apply to the next decl
            if (peek().text == "[[")
            {
                if (consumeCxxAttributeAndCheckPacked())
                    pending_packed_attr = true;
                continue;
            }
            if (peek().text == "__attribute__")
            {
                if (consumeGccAttributeAndCheckPacked())
                    pending_packed_attr = true;
                continue;
            }

            // Skip braced blocks (anonymous extern blocks, init data, etc.)
            if (peek().text == "{")
            {
                skipBalancedBlock();
                pending_packed_attr = false;
                continue;
            }

            // Reset pending attr on any other token — keeps it strictly
            // attached to the immediately-following decl.
            pending_packed_attr = false;
            advance();
        }
    }

    void skipTemplateDecl()
    {
        // peek() == "template"
        advance();
        if (atEnd() || peek().text != "<")
        {
            skipToEndOfStatement();
            return;
        }
        advance();
        int depth = 1;
        while (!atEnd() && depth > 0)
        {
            if (peek().text == "<")
                ++depth;
            else if (peek().text == ">")
                --depth;
            advance();
        }
        // Skip the templated declaration that follows
        skipToEndOfStatement();
    }
};

} // namespace detail

inline ScopeResult discoverScopes(std::string_view clean_source,
                                  const std::string& filename,
                                  core::AnalysisResult& diagnostics)
{
    detail::Parser p(clean_source, filename, diagnostics);
    return p.run();
}

} // namespace core::parser
