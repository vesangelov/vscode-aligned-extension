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
#include <set>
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

    // Unevaluated arguments of alignas(...) / aligned(...) on the type itself.
    std::vector<std::vector<std::string>> align_exprs;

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

// `using X = T;` / `typedef T X;` where T is not a plain primitive. Resolved
// lazily by Stage 4, because T may be a struct, a stdlib type or another alias.
struct TypeAlias
{
    std::vector<std::string> type_tokens;
    bool is_pointer = false;
    std::vector<std::vector<std::string>> array_dims; // unevaluated extents
};

// Key under which an unnamed nested struct/union is cached between stages.
// The byte offset of its `{` is unique and known to both Stage 2 and Stage 3.
inline std::string anonymousTypeKey(std::size_t body_start)
{
    return "<anonymous@" + std::to_string(body_start) + ">";
}

struct ScopeResult
{
    std::vector<ScopeInfo> scopes;
    std::map<std::string, PrimitiveType> typedefs;
    std::map<std::string, TypeAlias> aliases;

    // Named integer constants (object-like #defines, const/constexpr
    // variables, enumerators) as unevaluated token lists.
    std::map<std::string, std::vector<std::string>> constants;
    std::vector<UnresolvableTypedef> unresolvable_typedefs;
};

namespace detail
{

// Built-in integer/floating types may be spelled in any order
// (`long unsigned int` == `unsigned long`), so count the keywords.
inline std::optional<PrimitiveType> recognizeBuiltinType(const std::vector<std::string>& toks)
{
    int n_signed = 0, n_unsigned = 0, n_short = 0, n_long = 0, n_int = 0;
    int n_char = 0, n_bool = 0, n_float = 0, n_double = 0;
    for (const auto& t : toks)
    {
        if (t == "signed" || t == "__signed__")
            ++n_signed;
        else if (t == "unsigned")
            ++n_unsigned;
        else if (t == "short")
            ++n_short;
        else if (t == "long")
            ++n_long;
        else if (t == "int")
            ++n_int;
        else if (t == "char")
            ++n_char;
        else if (t == "bool" || t == "_Bool")
            ++n_bool;
        else if (t == "float")
            ++n_float;
        else if (t == "double")
            ++n_double;
        else
            return std::nullopt;
    }
    if (toks.empty())
        return std::nullopt;
    const bool uns = n_unsigned > 0;
    if (n_bool > 0)
        return PrimitiveType::BOOL;
    if (n_char > 0)
        return uns ? PrimitiveType::UCHAR : PrimitiveType::CHAR;
    if (n_float > 0)
        return PrimitiveType::FLOAT;
    if (n_double > 0)
        return n_long > 0 ? PrimitiveType::LONG_DOUBLE : PrimitiveType::DOUBLE;
    if (n_short > 0)
        return uns ? PrimitiveType::USHORT : PrimitiveType::SHORT;
    if (n_long >= 2)
        return uns ? PrimitiveType::ULONGLONG : PrimitiveType::LONGLONG;
    if (n_long == 1)
        return uns ? PrimitiveType::ULONG : PrimitiveType::LONG;
    return uns ? PrimitiveType::UINT : PrimitiveType::INT;
}

inline std::optional<PrimitiveType> recognizePrimitiveType(const std::vector<std::string>& toks)
{
    if (auto builtin = recognizeBuiltinType(toks))
        return builtin;

    // Library names: `uint8_t`, `std::uint8_t` or `::uint8_t`.
    std::size_t first = 0;
    if (toks.size() == 3 && toks[0] == "std" && toks[1] == "::")
        first = 2;
    else if (toks.size() == 2 && toks[0] == "::")
        first = 1;
    if (toks.size() != first + 1)
        return std::nullopt;

    static const std::map<std::string, PrimitiveType> table = {
        { "int8_t", PrimitiveType::INT8 },         { "uint8_t", PrimitiveType::UINT8 },
        { "int16_t", PrimitiveType::INT16 },       { "uint16_t", PrimitiveType::UINT16 },
        { "int32_t", PrimitiveType::INT32 },       { "uint32_t", PrimitiveType::UINT32 },
        { "int64_t", PrimitiveType::INT64 },       { "uint64_t", PrimitiveType::UINT64 },
        { "int_least8_t", PrimitiveType::INT8 },   { "uint_least8_t", PrimitiveType::UINT8 },
        { "int_least16_t", PrimitiveType::INT16 }, { "uint_least16_t", PrimitiveType::UINT16 },
        { "int_least32_t", PrimitiveType::INT32 }, { "uint_least32_t", PrimitiveType::UINT32 },
        { "int_least64_t", PrimitiveType::INT64 }, { "uint_least64_t", PrimitiveType::UINT64 },
        { "intmax_t", PrimitiveType::INT64 },      { "uintmax_t", PrimitiveType::UINT64 },
        { "size_t", PrimitiveType::SIZE_T },       { "ptrdiff_t", PrimitiveType::PTRDIFF_T },
        { "uintptr_t", PrimitiveType::SIZE_T },    { "intptr_t", PrimitiveType::PTRDIFF_T },
        { "ssize_t", PrimitiveType::PTRDIFF_T },   { "nullptr_t", PrimitiveType::POINTER },
        { "char8_t", PrimitiveType::UINT8 },       { "char16_t", PrimitiveType::UINT16 },
        { "char32_t", PrimitiveType::UINT32 },
    };
    if (auto it = table.find(toks[first]); it != table.end())
        return it->second;
    if (first == 2 && toks[2] == "byte")
        return PrimitiveType::UINT8;
    return std::nullopt;
}

inline bool isTypeKeyword(std::string_view t)
{
    return t == "struct" || t == "class" || t == "union" || t == "enum";
}

// Interprets the tokens of a complete type-id (`const Foo*`, `int[4]`,
// `void (*)(int)`). Returns nullopt for shapes with no usable size.
inline std::optional<TypeAlias> parseTypeId(const std::vector<std::string>& toks)
{
    TypeAlias a;
    std::vector<std::string> t;
    int angle = 0;
    for (std::size_t i = 0; i < toks.size(); ++i)
    {
        const std::string& x = toks[i];
        if (angle == 0 && (x == "const" || x == "volatile" || x == "typename" || isTypeKeyword(x)))
            continue;
        if (x == "<")
            ++angle;
        else if (x == ">")
            --angle;
        else if (x == "(" && angle == 0)
        {
            if (i + 1 < toks.size() && (toks[i + 1] == "*" || toks[i + 1] == "&"))
            {
                a.type_tokens = { "void" };
                a.is_pointer = true;
                return a;
            }
            return std::nullopt; // function type or macro
        }
        t.push_back(x);
    }
    while (!t.empty() && t.back() == "]")
    {
        std::size_t open = t.size() - 1;
        int depth = 0;
        for (;; --open)
        {
            if (t[open] == "]")
                ++depth;
            else if (t[open] == "[" && --depth == 0)
                break;
            if (open == 0)
                return std::nullopt;
        }
        a.array_dims.insert(a.array_dims.begin(),
                            std::vector<std::string>(
                                t.begin() + static_cast<std::ptrdiff_t>(open) + 1, t.end() - 1));
        t.resize(open);
    }
    while (!t.empty() && (t.back() == "*" || t.back() == "&"))
    {
        a.is_pointer = true;
        t.pop_back();
    }
    if (t.empty())
        return std::nullopt;
    a.type_tokens = std::move(t);
    return a;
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
    std::vector<std::size_t> pragma_pack_stack_;
    std::set<std::string> ambiguous_constants_;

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

    // Skips a declaration we do not model: up to `;`, or to the end of a
    // function body. Unlike skipToEndOfStatement() this does not swallow the
    // declaration that follows `Foo make() { ... }`.
    void skipDeclaration()
    {
        bool initializer = false;
        while (!atEnd())
        {
            const auto t = peek().text;
            if (t == ";")
            {
                advance();
                return;
            }
            if (t == "}" || (peek().at_line_start && t == "#"))
                return;
            if (t == "{")
            {
                skipBalancedBlock();
                if (!initializer)
                    return;
                continue;
            }
            if (t == "=")
                initializer = true;
            advance();
        }
    }

    // Consumes the rest of a preprocessor directive, following `\\` line
    // continuations, and returns its tokens.
    std::vector<Token> takeDirectiveLine(std::size_t line)
    {
        std::vector<Token> out;
        while (!atEnd() && peek().line == line)
        {
            const Token t = peek();
            advance();
            if (t.text == "\\" && (atEnd() || peek().line != line))
            {
                ++line;
                continue;
            }
            out.push_back(t);
        }
        return out;
    }

    // ─── Attributes ────────────────────────────────────────────────────────

    bool atAttribute() const
    {
        if (atEnd())
            return false;
        const auto t = peek().text;
        return t == "[[" || t == "__attribute__" || t == "__declspec" || t == "alignas" ||
               t == "_Alignas";
    }

    // Consumes the attribute under the cursor. Records packing and alignment
    // requests; everything else is ignored.
    void consumeAttribute(bool& packed, std::vector<std::vector<std::string>>& aligns)
    {
        const bool cxx = peek().text == "[[";
        const bool is_alignas = peek().text == "alignas" || peek().text == "_Alignas";
        advance();
        if (!cxx)
        {
            if (!peekIs("("))
                return;
            advance();
        }
        std::vector<std::string> inner;
        int depth = 1;
        while (!atEnd())
        {
            const auto t = peek().text;
            if (t == "(" || t == "[[")
                ++depth;
            else if ((t == ")" || t == "]]") && --depth == 0)
            {
                advance();
                break;
            }
            inner.emplace_back(t);
            advance();
        }
        if (is_alignas)
        {
            aligns.push_back(std::move(inner));
            return;
        }
        for (std::size_t i = 0; i < inner.size(); ++i)
        {
            if (inner[i] == "packed" || inner[i] == "__packed__")
                packed = true;
            if (inner[i] != "aligned" && inner[i] != "__aligned__" && inner[i] != "align")
                continue;
            std::vector<std::string> arg;
            if (i + 1 < inner.size() && inner[i + 1] == "(")
            {
                int d = 1;
                for (i += 2; i < inner.size(); ++i)
                {
                    if (inner[i] == "(")
                        ++d;
                    else if (inner[i] == ")" && --d == 0)
                        break;
                    arg.push_back(inner[i]);
                }
            }
            if (arg.empty())
                arg.emplace_back("16"); // bare `aligned` = max useful alignment
            aligns.push_back(std::move(arg));
        }
    }

    // ─── Named constants ───────────────────────────────────────────────────

    void addConstant(const std::string& name, std::vector<std::string> expr)
    {
        if (name.empty() || expr.empty() || ambiguous_constants_.count(name) != 0)
            return;
        auto [it, inserted] = result_.constants.emplace(name, expr);
        if (!inserted && it->second != expr)
        {
            // Redefined with another value (typically under #ifdef): we can't
            // tell which one applies, so treat the name as unknown.
            result_.constants.erase(it);
            ambiguous_constants_.insert(name);
        }
    }

    void addScopedConstant(const std::string& name, const std::vector<std::string>& expr)
    {
        addConstant(name, expr);
        if (currentParentIndex() >= 0)
            addConstant(buildQualifiedName(name), expr);
    }

    // `const int N = 4;`, `static constexpr size_t kCap{16};`
    // Cursor is on const/constexpr. Only looks ahead — never consumes.
    void recordConstantVariable()
    {
        std::string last_id;
        for (std::size_t i = pos_; i < tokens_.size() && i < pos_ + 16; ++i)
        {
            const Token& t = tokens_[i];
            if (t.is_id)
            {
                last_id = std::string(t.text);
                continue;
            }
            if (t.text == "::")
                continue;
            if (t.text != "=" && t.text != "{")
                return;
            const std::string_view close = (t.text == "=") ? ";" : "}";
            std::vector<std::string> expr;
            for (++i; i < tokens_.size() && tokens_[i].text != close; ++i)
            {
                if (tokens_[i].text == ";" || tokens_[i].text == "{" || expr.size() > 64)
                    return;
                expr.emplace_back(tokens_[i].text);
            }
            addScopedConstant(last_id, expr);
            return;
        }
    }

    // ─── Enums ─────────────────────────────────────────────────────────────

    // Namespace-level names are registered bare; names local to a class are
    // registered qualified, so two classes with their own `value_type` don't
    // clash. Stage 4 looks both forms up.
    template <typename Map, typename Value>
    void registerName(Map& map, const std::string& name, const Value& value)
    {
        map[currentParentIndex() < 0 ? name : buildQualifiedName(name)] = value;
    }

    // Cursor on `enum`. Handles definitions, forward declarations and
    // elaborated uses (`enum Color c;`). Leaves trailing declarators in place.
    void parseEnum(bool is_typedef)
    {
        advance(); // enum
        if (peekIs("class") || peekIs("struct"))
            advance();
        bool packed = false;
        std::vector<std::vector<std::string>> aligns;
        while (atAttribute())
            consumeAttribute(packed, aligns);

        std::string name;
        while (!atEnd() && peek().is_id)
        {
            name = std::string(peek().text);
            advance();
        }
        std::vector<std::string> underlying;
        if (peekIs(":"))
        {
            advance();
            while (!atEnd() && (peek().is_id || peek().text == "::"))
            {
                underlying.emplace_back(peek().text);
                advance();
            }
        }
        const bool has_body = peekIs("{");
        if (!has_body && !peekIs(";"))
        {
            // `enum Color c;` / `enum Color f() {...}` / `typedef enum E E;`
            if (is_typedef)
                registerTypedef(readDeclaration(), { name });
            else
                skipDeclaration();
            return;
        }

        std::optional<PrimitiveType> prim;
        if (underlying.empty())
            prim = packed ? PrimitiveType::UINT8 : PrimitiveType::INT;
        else if (auto p = recognizePrimitiveType(underlying))
            prim = p;
        else if (auto it = result_.typedefs.find(underlying.back()); it != result_.typedefs.end())
            prim = it->second;

        if (has_body)
        {
            advance();
            std::vector<std::string> base; // value of the last explicit enumerator
            std::size_t delta = 0;
            while (!atEnd() && peek().text != "}")
            {
                if (peek().at_line_start && peek().text == "#")
                {
                    parsePreprocessor();
                    continue;
                }
                if (!peek().is_id)
                {
                    advance();
                    continue;
                }
                const std::string enumerator(peek().text);
                advance();
                while (atAttribute())
                    consumeAttribute(packed, aligns);
                if (peekIs("="))
                {
                    advance();
                    base.assign(1, "(");
                    int depth = 0;
                    while (!atEnd() && peek().text != "}" && (depth > 0 || peek().text != ","))
                    {
                        if (peek().text == "(")
                            ++depth;
                        else if (peek().text == ")")
                            --depth;
                        base.emplace_back(peek().text);
                        advance();
                    }
                    base.emplace_back(")");
                    delta = 0;
                }
                std::vector<std::string> value = base;
                if (!value.empty())
                    value.emplace_back("+");
                value.push_back(std::to_string(delta++));
                addScopedConstant(enumerator, value);
                if (peekIs(","))
                    advance();
            }
            if (!atEnd())
                advance(); // }
        }
        if (!name.empty() && prim)
            registerName(result_.typedefs, name, *prim);

        if (is_typedef)
        {
            const auto decl = readDeclaration();
            if (prim)
                for (const auto& t : decl)
                    if (t.is_id && !t.text.empty())
                        registerName(result_.typedefs, std::string(t.text), *prim);
            return;
        }
        if (peekIs(";"))
            advance();
    }

    // Collects tokens up to and including the next `;` (not returned).
    std::vector<Token> readDeclaration()
    {
        std::vector<Token> out;
        while (!atEnd() && peek().text != ";" && peek().text != "{" && peek().text != "}")
        {
            out.push_back(peek());
            advance();
        }
        if (peekIs(";"))
            advance();
        else if (peekIs("{"))
            skipDeclaration();
        return out;
    }

    void registerAlias(const std::string& name, const std::vector<std::string>& type_tokens)
    {
        if (name.empty())
            return;
        if (auto p = recognizePrimitiveType(type_tokens))
        {
            registerName(result_.typedefs, name, *p);
            return;
        }
        std::string joined;
        for (std::size_t k = 0; k < type_tokens.size(); ++k)
        {
            if (k > 0)
                joined += ' ';
            joined += type_tokens[k];
        }
        result_.unresolvable_typedefs.push_back({ name, joined });

        auto alias = parseTypeId(type_tokens);
        // `typedef struct Foo Foo;` is not a new name.
        if (alias && !(alias->type_tokens.size() == 1 && alias->type_tokens[0] == name))
            registerName(result_.aliases, name, *alias);
    }

    // Handles the part of a typedef after the keyword. `base` carries the
    // type when it was already consumed (`typedef struct {...}` / enum).
    void registerTypedef(const std::vector<Token>& toks, std::vector<std::string> base)
    {
        // Function / array pointer: `typedef R (*name)(args);`
        for (std::size_t i = 0; i + 3 < toks.size(); ++i)
        {
            if (toks[i].text != "(" || toks[i + 1].text != "*")
                continue;
            std::size_t k = i + 2;
            while (k < toks.size() && toks[k].text == "const")
                ++k;
            if (k + 1 < toks.size() && toks[k].is_id && toks[k + 1].text == ")")
                registerAlias(std::string(toks[k].text), { "void", "*" });
            return;
        }

        // Split `T a, *b, c[4]` on top-level commas.
        std::vector<std::vector<std::string>> parts(1);
        int depth = 0;
        for (const auto& t : toks)
        {
            if (t.text == "<" || t.text == "(" || t.text == "[")
                ++depth;
            else if (t.text == ">" || t.text == ")" || t.text == "]")
                --depth;
            if (t.text == "," && depth == 0)
            {
                parts.emplace_back();
                continue;
            }
            parts.back().emplace_back(t.text);
        }
        for (std::size_t i = 0; i < parts.size(); ++i)
        {
            auto& part = parts[i];
            std::size_t dims = part.size();
            for (std::size_t k = 0; k < part.size(); ++k)
                if (part[k] == "[")
                {
                    dims = k;
                    break;
                }
            if (dims == 0 || dims > part.size())
                continue;
            const std::string name = part[dims - 1];
            if (!isIdStart(static_cast<unsigned char>(name[0])))
                continue;
            std::vector<std::string> type(part.begin(),
                                          part.begin() + static_cast<std::ptrdiff_t>(dims) - 1);
            if (i == 0 && base.empty())
            {
                base = type;
                while (!base.empty() && base.back() == "*")
                    base.pop_back();
            }
            else
                type.insert(type.begin(), base.begin(), base.end());
            type.insert(type.end(), part.begin() + static_cast<std::ptrdiff_t>(dims), part.end());
            registerAlias(name, type);
        }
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
            // #pragma pack(pop) — restore the value saved by the matching push
            pragma_pack_n_ = pragma_pack_stack_.empty() ? 0 : pragma_pack_stack_.back();
            if (!pragma_pack_stack_.empty())
                pragma_pack_stack_.pop_back();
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
            pragma_pack_stack_.push_back(pragma_pack_n_);
            while (!atEnd() && (peek().text == "," || peek().is_id))
                advance(); // consume "," and the optional identifier
            if (!atEnd() && peek().text == ")")
            {
                advance(); // push without a value keeps the current packing
                return;
            }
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

        const bool is_define =
            !atEnd() && peek().line == this_line && peek().is_id && peek().text == "define";
        const auto line = takeDirectiveLine(this_line);
        // Object-like macro: `#define NAME expr` (function-like macros have the
        // `(` glued to the name).
        if (is_define && line.size() >= 3 && line[1].is_id &&
            !(line[2].text == "(" && line[2].pos == line[1].pos + line[1].text.size()))
        {
            std::vector<std::string> expr;
            for (std::size_t i = 2; i < line.size(); ++i)
                expr.emplace_back(line[i].text);
            addConstant(std::string(line[1].text), std::move(expr));
        }
    }

    // ─── Typedef/using parsing ─────────────────────────────────────────────

    void parseTypedef()
    {
        advance(); // consume 'typedef'

        bool packed = false;
        std::vector<std::vector<std::string>> aligns;
        while (atAttribute())
            consumeAttribute(packed, aligns);
        if (!atEnd() && peek().text == "enum")
        {
            parseEnum(/*is_typedef=*/true);
            return;
        }
        if (!atEnd() && isTypeKeyword(peek().text))
        {
            // Only a definition needs the class parser.
            for (std::size_t i = pos_; i < tokens_.size(); ++i)
            {
                if (tokens_[i].text == "{")
                {
                    parseClassLikeDecl(packed, /*is_typedef=*/true);
                    return;
                }
                if (tokens_[i].text == ";" || tokens_[i].text == "*")
                    break;
            }
        }
        registerTypedef(readDeclaration(), {});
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

                registerAlias(alias_name, type_tokens);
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

    void parseClassLikeDecl(bool already_packed_attr, bool is_typedef = false)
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
        std::vector<std::vector<std::string>> aligns;
        while (atAttribute())
            consumeAttribute(packed_attr, aligns);

        // Optional name. An export macro may precede it (`class API Foo`), so
        // the last identifier before `{` or `:` wins.
        std::string name;
        while (!atEnd() && peek().is_id)
        {
            if (peek().text == "final" && (peekAheadIs(1, "{") || peekAheadIs(1, ":")))
            {
                advance();
                break;
            }
            name = std::string(peek().text);
            advance();
            while (atAttribute())
                consumeAttribute(packed_attr, aligns);
            if (peekIs("::"))
                advance(); // out-of-class definition: struct Outer::Inner {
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
            // `struct Foo x;`, `struct Foo* make() {...}`, `struct Foo<int> {...}`
            skipDeclaration();
            return;
        }

        // Open scope — emit ScopeInfo (or warn-and-skip)
        const std::size_t body_start = peek().pos;
        advance(); // consume {

        // What follows the closing brace: attributes and declarators.
        const std::size_t close = matchingBrace(pos_);
        std::vector<Token> trailing;
        {
            const std::size_t saved = pos_;
            pos_ = (close < tokens_.size()) ? close + 1 : close;
            while (!atEnd() && peek().text != ";" && peek().text != "{" && peek().text != "}" &&
                   !(peek().at_line_start && (peek().text == "#" || isTypeKeyword(peek().text))))
            {
                if (atAttribute())
                    consumeAttribute(packed_attr, aligns);
                else
                {
                    trailing.push_back(peek());
                    advance();
                }
            }
            pos_ = saved;
        }
        if (is_typedef && name.empty())
        {
            // C idiom: typedef struct { ... } Name;
            for (std::size_t i = 0; i < trailing.size(); ++i)
                if (trailing[i].is_id && (i == 0 || trailing[i - 1].text == ","))
                {
                    name = std::string(trailing[i].text);
                    break;
                }
        }

        // Unnamed struct/union: a nested one contributes to its parent's
        // layout, so it is still parsed; at file scope there is nothing to
        // report.
        const bool is_anon = name.empty();
        if (is_anon && currentParentIndex() < 0)
        {
            emitWarn(core::diag::ANONYMOUS_STRUCT, "Anonymous struct/union skipped", kw_line);
            skipBalancedBlock_RestOfBody();
            return;
        }

        ScopeInfo info;
        info.kind = kind;
        info.name = name;
        info.qualified_name = is_anon ? std::string{} : buildQualifiedName(name);
        info.is_anonymous = is_anon;
        info.align_exprs = std::move(aligns);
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
        if (info.is_pragma_packed && !is_anon)
            emitWarn(core::diag::PRAGMA_PACK_DETECTED,
                     "Struct '" + name + "' uses #pragma pack(" + std::to_string(info.pack_n) +
                         "); layout modeled, reordering suppressed",
                     kw_line,
                     name);
        if (info.is_attribute_packed && !is_anon)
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
        if (is_typedef)
            registerTypedef(trailing, { name });
        if (close >= tokens_.size())
            return;
        while (!atEnd() && peek().text != ";" && peek().text != "}" &&
               !(peek().at_line_start && (peek().text == "#" || isTypeKeyword(peek().text))))
        {
            if (peek().text == "{")
                skipBalancedBlock();
            else
                advance();
        }
        if (peekIs(";"))
            advance();
    }

    // `from` is the first token after an opening `{`. Returns the index of the
    // matching `}` or tokens_.size() when the file ends first.
    std::size_t matchingBrace(std::size_t from) const
    {
        int depth = 1;
        for (std::size_t i = from; i < tokens_.size(); ++i)
        {
            if (tokens_[i].text == "{")
                ++depth;
            else if (tokens_[i].text == "}" && --depth == 0)
                return i;
        }
        return tokens_.size();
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
                if (t == "enum")
                {
                    parseEnum(/*is_typedef=*/false);
                    continue;
                }
                if (t == "typedef")
                {
                    parseTypedef();
                    continue;
                }
                if (t == "using")
                {
                    parseUsingDecl();
                    continue;
                }
                if (t == "template")
                {
                    skipTemplateDecl();
                    continue;
                }
                if (t == "friend")
                {
                    skipDeclaration();
                    continue;
                }
                if (t == "constexpr" || t == "const")
                    recordConstantVariable();
            }

            // Recognize attributes preceding a nested class
            if (peek().text == "[[" || peek().text == "__attribute__")
            {
                bool packed = false;
                std::vector<std::vector<std::string>> ignored;
                consumeAttribute(packed, ignored);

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
                if (t == "enum")
                {
                    pending_packed_attr = false;
                    parseEnum(/*is_typedef=*/false);
                    continue;
                }
                if (t == "constexpr" || t == "const")
                    recordConstantVariable();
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
            if (peek().text == "[[" || peek().text == "__attribute__")
            {
                std::vector<std::vector<std::string>> ignored;
                consumeAttribute(pending_packed_attr, ignored);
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
        skipDeclaration();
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
