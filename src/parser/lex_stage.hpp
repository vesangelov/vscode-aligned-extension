#pragma once

#include "core/analysis_result.hpp"
#include "core/diagnostic.hpp"

#include <cctype>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// Stage 1 of the lightweight parser — lexical preprocessing.
// Spec: ADR-0010 §"Stage 1: Lexical preprocessing — rules".
//
// Replaces comments and the bodies of string/char literals with placeholder
// spaces, preserving newlines and byte offsets. Extracts `// @struct-align:`
// annotations into a separate vector. After this pass, downstream stages
// (scope discovery, field classification) can run regex/text matching
// without false positives from string literals or comments.

namespace core::parser
{

// Annotation extracted from a `// @struct-align: size=N align=M` comment.
// Line is 1-based and refers to the source line where the comment begins —
// per ADR-0005 §"Inline annotation grammar", the field that the annotation
// applies to is on the immediately FOLLOWING line; matching is the consumer's
// responsibility.
struct Annotation
{
    std::size_t line;      // 1-based source line of the comment
    std::size_t size;      // user-provided size
    std::size_t alignment; // user-provided alignment
};

struct LexResult
{
    // Same length as the input string. Comments and literal bodies replaced
    // with ASCII spaces; newlines preserved. Byte offsets in this string
    // correspond 1:1 to offsets in the original source.
    std::string clean_source;

    // Annotations harvested from `// @struct-align:` comments, in source order.
    std::vector<Annotation> annotations;
};

namespace detail
{

inline core::Diagnostic makeDiag(std::string_view code,
                                 core::Severity severity,
                                 std::string message,
                                 const std::string& filename,
                                 std::size_t line)
{
    core::Diagnostic d;
    d.code = std::string(code);
    d.severity = severity;
    d.message = std::move(message);
    d.location.file = filename;
    d.location.line = line;
    d.location.column = 0;
    return d;
}

inline bool isIdentChar(unsigned char c)
{
    return std::isalnum(c) != 0 || c == '_';
}

inline std::size_t skipSpacesTabs(std::string_view s, std::size_t pos)
{
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t'))
        ++pos;
    return pos;
}

// Parses the body of a `//` comment (everything after the `//`) against the
// annotation grammar from ADR-0005.
//   //  ws  @struct-align:  ws  size  ws  =  ws  <int>  ws  align  ws  =  ws  <int>  ws
//
// Returns nullopt on any deviation. The caller must distinguish "this line
// looked like an annotation but was malformed" from "this line was just a
// comment, no annotation intended" by checking for the leading
// `@struct-align:` marker explicitly — only the former should emit a
// diagnostic.
inline std::optional<std::pair<std::size_t, std::size_t>> tryParseAnnotationBody(
    std::string_view body)
{
    auto pos = skipSpacesTabs(body, 0);
    constexpr std::string_view marker = "@struct-align:";
    if (body.substr(pos, marker.size()) != marker)
        return std::nullopt;
    pos += marker.size();
    pos = skipSpacesTabs(body, pos);

    // size keyword
    constexpr std::string_view size_kw = "size";
    if (body.substr(pos, size_kw.size()) != size_kw)
        return std::nullopt;
    pos += size_kw.size();
    pos = skipSpacesTabs(body, pos);
    if (pos >= body.size() || body[pos] != '=')
        return std::nullopt;
    ++pos;
    pos = skipSpacesTabs(body, pos);

    // size value
    std::size_t size_val = 0;
    bool any_digit = false;
    while (pos < body.size() && std::isdigit(static_cast<unsigned char>(body[pos])) != 0)
    {
        size_val = size_val * 10 + static_cast<std::size_t>(body[pos] - '0');
        ++pos;
        any_digit = true;
    }
    if (!any_digit)
        return std::nullopt;
    pos = skipSpacesTabs(body, pos);

    // align keyword
    constexpr std::string_view align_kw = "align";
    if (body.substr(pos, align_kw.size()) != align_kw)
        return std::nullopt;
    pos += align_kw.size();
    pos = skipSpacesTabs(body, pos);
    if (pos >= body.size() || body[pos] != '=')
        return std::nullopt;
    ++pos;
    pos = skipSpacesTabs(body, pos);

    // align value
    std::size_t align_val = 0;
    any_digit = false;
    while (pos < body.size() && std::isdigit(static_cast<unsigned char>(body[pos])) != 0)
    {
        align_val = align_val * 10 + static_cast<std::size_t>(body[pos] - '0');
        ++pos;
        any_digit = true;
    }
    if (!any_digit)
        return std::nullopt;

    pos = skipSpacesTabs(body, pos);
    if (pos != body.size())
        return std::nullopt; // trailing junk after align value

    return std::make_pair(size_val, align_val);
}

// Detects a string- or char-literal start at `pos`. Returns
// (prefix_length, quote_char, is_raw) on match. Recognized C++20 prefixes
// per ADR-0010 §"Stage 1" point 3:
//   strings:  (none)  u8  u  U  L  R  u8R  uR  UR  LR
//   chars:    (none)  u8  u  U  L
inline std::optional<std::tuple<std::size_t, char, bool>> detectLiteralStart(
    std::string_view source, std::size_t pos)
{
    auto match = [&](const char* prefix, std::size_t plen, char quote, bool is_raw)
        -> std::optional<std::tuple<std::size_t, char, bool>>
    {
        if (pos + plen >= source.size())
            return std::nullopt;
        for (std::size_t k = 0; k < plen; ++k)
            if (source[pos + k] != prefix[k])
                return std::nullopt;
        if (source[pos + plen] != quote)
            return std::nullopt;
        return std::make_tuple(plen, quote, is_raw);
    };

    // Raw strings (longest prefixes first)
    if (auto m = match("u8R", 3, '"', true))
        return m;
    if (auto m = match("uR", 2, '"', true))
        return m;
    if (auto m = match("UR", 2, '"', true))
        return m;
    if (auto m = match("LR", 2, '"', true))
        return m;
    if (auto m = match("R", 1, '"', true))
        return m;

    // Strings
    if (auto m = match("u8", 2, '"', false))
        return m;
    if (auto m = match("u", 1, '"', false))
        return m;
    if (auto m = match("U", 1, '"', false))
        return m;
    if (auto m = match("L", 1, '"', false))
        return m;
    if (pos < source.size() && source[pos] == '"')
        return std::make_tuple(std::size_t{ 0 }, '"', false);

    // Chars
    if (auto m = match("u8", 2, '\'', false))
        return m;
    if (auto m = match("u", 1, '\'', false))
        return m;
    if (auto m = match("U", 1, '\'', false))
        return m;
    if (auto m = match("L", 1, '\'', false))
        return m;
    if (pos < source.size() && source[pos] == '\'')
        return std::make_tuple(std::size_t{ 0 }, '\'', false);

    return std::nullopt;
}

} // namespace detail

inline LexResult lexicalPreprocess(std::string_view source,
                                   const std::string& filename,
                                   core::AnalysisResult& diagnostics)
{
    using namespace detail;

    LexResult result;
    result.clean_source.assign(source);

    std::size_t i = 0;
    std::size_t line = 1;

    auto wipeRange = [&](std::size_t from, std::size_t to)
    {
        for (std::size_t k = from; k < to && k < result.clean_source.size(); ++k)
            if (result.clean_source[k] != '\n')
                result.clean_source[k] = ' ';
    };

    auto countNewlines = [&](std::size_t from, std::size_t to)
    {
        for (std::size_t k = from; k < to && k < source.size(); ++k)
            if (source[k] == '\n')
                ++line;
    };

    auto pushError = [&](std::string_view code, std::string msg, std::size_t at_line)
    {
        diagnostics.errors.push_back(
            makeDiag(code, core::Severity::Error, std::move(msg), filename, at_line));
    };

    while (i < source.size())
    {
        const char c = source[i];

        // ─── Block comment ─────────────────────────────────────────────────
        if (c == '/' && i + 1 < source.size() && source[i + 1] == '*')
        {
            const std::size_t start_line = line;
            const std::size_t start = i;
            std::size_t j = i + 2;
            bool closed = false;
            while (j + 1 < source.size())
            {
                if (source[j] == '*' && source[j + 1] == '/')
                {
                    closed = true;
                    j += 2;
                    break;
                }
                ++j;
            }
            if (!closed)
            {
                pushError(diag::PARSE_ERROR, "Unterminated block comment", start_line);
                wipeRange(start, source.size());
                countNewlines(start, source.size());
                return result;
            }
            wipeRange(start, j);
            countNewlines(start, j);
            i = j;
            continue;
        }

        // ─── Line comment ──────────────────────────────────────────────────
        if (c == '/' && i + 1 < source.size() && source[i + 1] == '/')
        {
            const std::size_t start = i;
            std::size_t end = i + 2;
            while (end < source.size() && source[end] != '\n')
                ++end;

            const std::string_view body = source.substr(i + 2, end - i - 2);

            // Annotation extraction.
            const std::size_t scan = skipSpacesTabs(body, 0);
            constexpr std::string_view marker = "@struct-align:";
            const bool starts_with_marker = body.substr(scan, marker.size()) == marker;

            if (starts_with_marker)
            {
                if (auto vals = tryParseAnnotationBody(body))
                    result.annotations.push_back({ line, vals->first, vals->second });
                else
                    diagnostics.warnings.push_back(makeDiag(diag::ANNOTATION_PARSE_ERROR,
                                                            core::Severity::Warning,
                                                            "Malformed @struct-align annotation",
                                                            filename,
                                                            line));
            }

            wipeRange(start, end);
            i = end;
            continue;
        }

        // ─── String / char literal ─────────────────────────────────────────
        const bool at_boundary =
            (i == 0) || !isIdentChar(static_cast<unsigned char>(source[i - 1]));

        if (at_boundary)
        {
            if (auto lit = detectLiteralStart(source, i))
            {
                const auto [prefix_len, quote, is_raw] = *lit;
                const std::size_t start_line = line;
                const std::size_t quote_pos = i + prefix_len;

                if (is_raw)
                {
                    // Raw string: <prefix>R"<delim>(<body>)<delim>"
                    const std::size_t delim_start = quote_pos + 1;
                    std::size_t delim_end = delim_start;
                    while (delim_end < source.size() && source[delim_end] != '(')
                    {
                        // Per the C++ grammar, delimiter chars exclude:
                        // ` ()\\\t\v\f\n` — we tolerate; it'll just fail to
                        // match `(` if invalid.
                        ++delim_end;
                    }
                    if (delim_end == source.size())
                    {
                        pushError(diag::PARSE_ERROR,
                                  "Unterminated raw string literal (no opening paren)",
                                  start_line);
                        wipeRange(i, source.size());
                        countNewlines(i, source.size());
                        return result;
                    }
                    const std::string_view delim =
                        source.substr(delim_start, delim_end - delim_start);

                    // Body starts after `(`. Search for `)` <delim> `"`.
                    const std::size_t body_start = delim_end + 1;
                    std::size_t body_end = body_start;
                    bool found = false;
                    while (body_end < source.size())
                    {
                        if (source[body_end] == ')' &&
                            body_end + 1 + delim.size() < source.size() &&
                            source.substr(body_end + 1, delim.size()) == delim &&
                            source[body_end + 1 + delim.size()] == '"')
                        {
                            found = true;
                            break;
                        }
                        ++body_end;
                    }
                    if (!found)
                    {
                        pushError(diag::PARSE_ERROR,
                                  "Unterminated raw string literal "
                                  "(closing delimiter not found)",
                                  start_line);
                        wipeRange(i, source.size());
                        countNewlines(i, source.size());
                        return result;
                    }

                    // Wipe only the body (between `(` and `)`); keep parens,
                    // delimiter, and quotes for downstream offset stability.
                    wipeRange(body_start, body_end);
                    countNewlines(body_start, body_end);
                    i = body_end + 1 + delim.size() + 1; // past closing "
                    continue;
                }

                // Non-raw string or char literal.
                const std::size_t body_start = quote_pos + 1;
                std::size_t j = body_start;
                bool closed = false;
                while (j < source.size())
                {
                    if (source[j] == '\\' && j + 1 < source.size())
                    {
                        j += 2;
                        continue;
                    }
                    if (source[j] == quote)
                    {
                        closed = true;
                        break;
                    }
                    if (source[j] == '\n')
                    {
                        pushError(diag::PARSE_ERROR,
                                  quote == '"' ? "Unterminated string literal at newline"
                                               : "Unterminated character literal at newline",
                                  start_line);
                        wipeRange(i, source.size());
                        countNewlines(i, source.size());
                        return result;
                    }
                    ++j;
                }
                if (!closed)
                {
                    pushError(diag::PARSE_ERROR,
                              quote == '"' ? "Unterminated string literal"
                                           : "Unterminated character literal",
                              start_line);
                    wipeRange(i, source.size());
                    countNewlines(i, source.size());
                    return result;
                }
                wipeRange(body_start, j);
                countNewlines(body_start, j);
                i = j + 1;
                continue;
            }
        }

        // ─── Default: advance one byte, track newlines ─────────────────────
        if (c == '\n')
            ++line;
        ++i;
    }

    return result;
}

} // namespace core::parser
