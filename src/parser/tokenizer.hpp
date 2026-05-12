#pragma once

#include <cctype>
#include <cstddef>
#include <string_view>
#include <vector>

// Shared tokenizer used by parser stages 2, 3, and 4. Operates on Stage 1's
// clean source where comments and literal bodies have been wiped to spaces.
//
// Emits only the token kinds the rest of the parser needs to distinguish:
// identifiers, numbers, two-char punctuation (::, [[, ]]), and single-char
// punctuation. Whitespace and newlines are consumed but tracked via the
// `line` and `at_line_start` fields on each token.

namespace core::parser
{

struct Token
{
    std::string_view text;
    std::size_t      pos           = 0;    // byte offset in the source
    std::size_t      line          = 1;    // 1-based line where the token starts
    bool             is_id         = false; // identifier-like
    bool             is_num        = false;
    bool             at_line_start = false; // first non-whitespace token on its line
};

inline bool isIdStart(unsigned char c)
{
    return std::isalpha(c) != 0 || c == '_';
}

inline bool isIdCont(unsigned char c)
{
    return std::isalnum(c) != 0 || c == '_';
}

inline std::vector<Token> tokenize(std::string_view src)
{
    std::vector<Token> tokens;
    std::size_t i          = 0;
    std::size_t line       = 1;
    bool        fresh_line = true;

    auto emit = [&](std::string_view text, std::size_t at, bool is_id, bool is_num) {
        tokens.push_back({text, at, line, is_id, is_num, fresh_line});
        fresh_line = false;
    };

    while (i < src.size())
    {
        const char c = src[i];

        if (c == '\n')
        {
            ++line;
            fresh_line = true;
            ++i;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f')
        {
            ++i;
            continue;
        }

        // Identifier
        if (isIdStart(static_cast<unsigned char>(c)))
        {
            std::size_t start = i;
            while (i < src.size() && isIdCont(static_cast<unsigned char>(src[i])))
                ++i;
            emit(src.substr(start, i - start), start, true, false);
            continue;
        }

        // Number — permissive: allow hex / digit-separator / suffix chars.
        if (std::isdigit(static_cast<unsigned char>(c)) != 0)
        {
            std::size_t start = i;
            while (i < src.size())
            {
                const char ch = src[i];
                if (std::isalnum(static_cast<unsigned char>(ch)) != 0
                    || ch == '\'' || ch == '.')
                {
                    ++i;
                }
                else
                {
                    break;
                }
            }
            emit(src.substr(start, i - start), start, false, true);
            continue;
        }

        // Two-char punctuation we recognize semantically
        if (c == ':' && i + 1 < src.size() && src[i + 1] == ':')
        {
            emit(src.substr(i, 2), i, false, false);
            i += 2;
            continue;
        }
        if (c == '[' && i + 1 < src.size() && src[i + 1] == '[')
        {
            emit(src.substr(i, 2), i, false, false);
            i += 2;
            continue;
        }
        if (c == ']' && i + 1 < src.size() && src[i + 1] == ']')
        {
            emit(src.substr(i, 2), i, false, false);
            i += 2;
            continue;
        }

        // Single-char punctuation
        emit(src.substr(i, 1), i, false, false);
        ++i;
    }

    return tokens;
}

} // namespace core::parser
