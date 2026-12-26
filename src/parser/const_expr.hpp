#pragma once

#include <cctype>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Tiny integer constant-expression evaluator used for array bounds, bitfield
// widths and alignas() arguments:
//
//     char name[MAX_LEN + 1];
//     char pad[64 - 2 * sizeof(int)];
//
// Anything outside the supported grammar evaluates to std::nullopt, so callers
// can report "unknown" instead of guessing a size.
//
// Grammar (usual C precedence):  | & << >> + - * / % unary( + - ~ ) ( ) sizeof alignof

namespace core::parser
{

// Parses a C/C++ integer literal: decimal, hex, octal, binary, digit
// separators and any u/l/z suffix.
inline std::optional<long long> parseIntLiteral(std::string_view text)
{
    std::string digits;
    for (const char c : text)
        if (c != '\'')
            digits += c;

    unsigned long long base = 10;
    std::size_t i = 0;
    if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X'))
    {
        base = 16;
        i = 2;
    }
    else if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'b' || digits[1] == 'B'))
    {
        base = 2;
        i = 2;
    }
    else if (digits.size() > 1 && digits[0] == '0')
    {
        base = 8;
        i = 1;
    }

    constexpr unsigned long long kMax = 0x7fffffffffffffffULL;
    unsigned long long value = 0;
    bool any = (base == 8);
    for (; i < digits.size(); ++i)
    {
        const char c = static_cast<char>(std::tolower(static_cast<unsigned char>(digits[i])));
        unsigned long long d = 0;
        if (c >= '0' && c <= '9')
            d = static_cast<unsigned long long>(c - '0');
        else if (base == 16 && c >= 'a' && c <= 'f')
            d = static_cast<unsigned long long>(c - 'a') + 10;
        else
            break;
        if (d >= base || value > (kMax - d) / base)
            return std::nullopt;
        value = value * base + d;
        any = true;
    }
    for (; i < digits.size(); ++i)
    {
        const char c = static_cast<char>(std::tolower(static_cast<unsigned char>(digits[i])));
        if (c != 'u' && c != 'l' && c != 'z')
            return std::nullopt; // floating literal or user-defined suffix
    }
    if (!any)
        return std::nullopt;
    return static_cast<long long>(value);
}

class ConstExprEvaluator
{
public:
    using Tokens = std::vector<std::string>;
    // Resolves a (possibly qualified) identifier such as "MAX" or "Cfg::kSize".
    using IdLookup = std::function<std::optional<long long>(const std::string&)>;
    // sizeof(T) when `want_align` is false, alignof(T) otherwise.
    using TypeQuery = std::function<std::optional<long long>(const Tokens&, bool want_align)>;

    ConstExprEvaluator(const Tokens& tokens, IdLookup ids, TypeQuery types)
        : t_(tokens), ids_(std::move(ids)), types_(std::move(types))
    {
    }

    std::optional<long long> evaluate()
    {
        if (t_.empty())
            return std::nullopt;
        const long long v = parseOr();
        if (failed_ || pos_ != t_.size())
            return std::nullopt;
        return v;
    }

private:
    // Values are kept well inside the long long range so no operation below
    // can overflow.
    static constexpr long long kLimit = 1'099'511'627'776LL; // 2^40

    const Tokens& t_;
    IdLookup ids_;
    TypeQuery types_;
    std::size_t pos_ = 0;
    int depth_ = 0;
    bool failed_ = false;

    bool is(std::string_view s, std::size_t ahead = 0) const
    {
        return pos_ + ahead < t_.size() && t_[pos_ + ahead] == s;
    }
    long long fail()
    {
        failed_ = true;
        return 0;
    }
    long long check(long long v)
    {
        return (v > kLimit || v < -kLimit) ? fail() : v;
    }

    // Signed on purpose: this follows C, where these constants are signed.
    // NOLINTBEGIN(hicpp-signed-bitwise)
    long long parseOr()
    {
        long long v = parseAnd();
        while (!failed_ && is("|") && !is("|", 1))
        {
            ++pos_;
            v |= parseAnd();
        }
        return v;
    }
    long long parseAnd()
    {
        long long v = parseShift();
        while (!failed_ && is("&") && !is("&", 1))
        {
            ++pos_;
            v &= parseShift();
        }
        return v;
    }
    long long parseShift()
    {
        long long v = parseAdd();
        while (!failed_ && ((is("<") && is("<", 1)) || (is(">") && is(">", 1))))
        {
            const bool left = is("<");
            pos_ += 2;
            const long long n = parseAdd();
            if (n < 0 || n > 40 || v < 0)
                return fail();
            if (left && v > (kLimit >> n))
                return fail();
            v = left ? (v << n) : (v >> n);
        }
        return v;
    }
    long long parseAdd()
    {
        long long v = parseMul();
        while (!failed_ && (is("+") || is("-")))
        {
            const bool add = is("+");
            ++pos_;
            const long long r = parseMul();
            v = check(add ? v + r : v - r);
        }
        return v;
    }
    long long parseMul()
    {
        long long v = parseUnary();
        while (!failed_ && (is("*") || is("/") || is("%")))
        {
            const char op = t_[pos_][0];
            ++pos_;
            const long long r = parseUnary();
            if (failed_)
                return 0;
            if (op == '*')
            {
                const long long av = v < 0 ? -v : v;
                const long long ar = r < 0 ? -r : r;
                if (ar != 0 && av > kLimit / ar)
                    return fail();
                v *= r;
            }
            else if (r == 0)
                return fail();
            else
                v = (op == '/') ? v / r : v % r;
        }
        return v;
    }
    long long parseUnary()
    {
        if (++depth_ > 64)
            return fail();
        long long v = 0;
        if (is("-"))
        {
            ++pos_;
            v = -parseUnary();
        }
        else if (is("+"))
        {
            ++pos_;
            v = parseUnary();
        }
        else if (is("~"))
        {
            ++pos_;
            v = ~parseUnary();
        }
        else
            v = parsePrimary();
        --depth_;
        return v;
    }
    // NOLINTEND(hicpp-signed-bitwise)
    long long parsePrimary()
    {
        if (failed_ || pos_ >= t_.size())
            return fail();
        if (is("("))
        {
            ++pos_;
            const long long v = parseOr();
            if (!is(")"))
                return fail();
            ++pos_;
            return v;
        }
        const std::string& tok = t_[pos_];
        if (tok == "sizeof" || tok == "alignof" || tok == "_Alignof")
        {
            const bool want_align = tok != "sizeof";
            ++pos_;
            if (!is("("))
                return fail();
            ++pos_;
            Tokens type;
            int depth = 1;
            for (; pos_ < t_.size(); ++pos_)
            {
                if (t_[pos_] == "(")
                    ++depth;
                else if (t_[pos_] == ")" && --depth == 0)
                    break;
                type.push_back(t_[pos_]);
            }
            if (pos_ >= t_.size() || !types_)
                return fail();
            ++pos_; // closing ')'
            const auto v = types_(type, want_align);
            return v ? check(*v) : fail();
        }
        const auto first = static_cast<unsigned char>(tok[0]);
        if (std::isdigit(first) != 0)
        {
            const auto v = parseIntLiteral(tok);
            ++pos_;
            return v ? check(*v) : fail();
        }
        if (std::isalpha(first) != 0 || first == '_')
        {
            std::string name = tok;
            ++pos_;
            while (is("::") && pos_ + 1 < t_.size())
            {
                name += "::" + t_[pos_ + 1];
                pos_ += 2;
            }
            if (!ids_)
                return fail();
            const auto v = ids_(name);
            return v ? check(*v) : fail();
        }
        return fail();
    }
};

} // namespace core::parser
