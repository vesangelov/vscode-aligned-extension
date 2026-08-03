#include "parser/lex_stage.hpp"

#include <gtest/gtest.h>

#include <algorithm>

namespace
{

using core::parser::lexicalPreprocess;
using core::parser::LexResult;

// Convenience wrapper for the common case (filename "x.hpp", fresh diagnostics).
struct LexCase
{
    std::string filename = "x.hpp";
    core::AnalysisResult diags;
    LexResult result;

    void run(std::string_view src)
    {
        result = lexicalPreprocess(src, filename, diags);
    }
};

} // namespace

// ─── Length and offset preservation ──────────────────────────────────────────

TEST(LexStage, EmptyInput_ReturnsEmpty)
{
    LexCase c;
    c.run("");
    EXPECT_EQ(c.result.clean_source.size(), 0u);
    EXPECT_TRUE(c.result.annotations.empty());
    EXPECT_TRUE(c.diags.warnings.empty());
    EXPECT_TRUE(c.diags.errors.empty());
}

TEST(LexStage, NoCommentsNoStrings_Unchanged)
{
    const std::string src = "struct Foo { int x; };\n";
    LexCase c;
    c.run(src);
    EXPECT_EQ(c.result.clean_source, src);
}

TEST(LexStage, LengthInvariant_Holds)
{
    const std::string src = "// header comment\n"
                            "/* multi\n"
                            "line */\n"
                            "struct S {\n"
                            "    char* msg = \"hello\";\n"
                            "    char  c   = 'a';\n"
                            "    // @struct-align: size=8 align=4\n"
                            "    int   x;\n"
                            "};\n";
    LexCase c;
    c.run(src);
    EXPECT_EQ(c.result.clean_source.size(), src.size());
}

// ─── Block comments ──────────────────────────────────────────────────────────

TEST(LexStage, BlockComment_ReplacedWithSpaces)
{
    LexCase c;
    c.run("a/*xxx*/b");
    EXPECT_EQ(c.result.clean_source, "a       b");
}

TEST(LexStage, BlockComment_PreservesNewlines)
{
    LexCase c;
    c.run("/*line1\nline2*/x");
    // Input is 16 chars: 7 chars before \n, \n, 7 chars after \n, x.
    // All comment chars wiped to spaces; newline preserved; x kept.
    EXPECT_EQ(c.result.clean_source, "       \n       x");
    EXPECT_EQ(c.result.clean_source.size(), 16u);
}

TEST(LexStage, BlockComment_Unterminated_Errors)
{
    LexCase c;
    c.run("/* never closes");
    ASSERT_EQ(c.diags.errors.size(), 1u);
    EXPECT_EQ(c.diags.errors[0].code, "PARSE_ERROR");
}

// ─── Line comments ───────────────────────────────────────────────────────────

TEST(LexStage, LineComment_ReplacedKeepsNewline)
{
    LexCase c;
    c.run("a// comment\nb");
    EXPECT_EQ(c.result.clean_source, "a          \nb");
}

TEST(LexStage, LineComment_AtEOF_NoNewline)
{
    LexCase c;
    c.run("// comment without newline");
    EXPECT_EQ(c.result.clean_source, "                          ");
}

// ─── Annotations ─────────────────────────────────────────────────────────────

TEST(LexStage, Annotation_HappyPath_Extracted)
{
    LexCase c;
    c.run("// @struct-align: size=24 align=8\n");
    ASSERT_EQ(c.result.annotations.size(), 1u);
    EXPECT_EQ(c.result.annotations[0].line, 1u);
    EXPECT_EQ(c.result.annotations[0].size, 24u);
    EXPECT_EQ(c.result.annotations[0].alignment, 8u);
    EXPECT_TRUE(c.diags.warnings.empty());
}

TEST(LexStage, Annotation_FlexibleWhitespace)
{
    LexCase c;
    c.run("//   @struct-align:size  =  24    align=  8\n");
    ASSERT_EQ(c.result.annotations.size(), 1u);
    EXPECT_EQ(c.result.annotations[0].size, 24u);
    EXPECT_EQ(c.result.annotations[0].alignment, 8u);
}

TEST(LexStage, Annotation_TrackedLineNumber)
{
    LexCase c;
    c.run("first\n"
          "second\n"
          "// @struct-align: size=4 align=4\n"
          "fourth\n");
    ASSERT_EQ(c.result.annotations.size(), 1u);
    EXPECT_EQ(c.result.annotations[0].line, 3u);
}

TEST(LexStage, Annotation_Malformed_EmitsWarning)
{
    LexCase c;
    c.run("// @struct-align: size=foo align=8\n");
    EXPECT_TRUE(c.result.annotations.empty());
    ASSERT_EQ(c.diags.warnings.size(), 1u);
    EXPECT_EQ(c.diags.warnings[0].code, "ANNOTATION_PARSE_ERROR");
    EXPECT_EQ(c.diags.warnings[0].location.line, 1u);
}

TEST(LexStage, Annotation_TrailingJunk_Malformed)
{
    LexCase c;
    c.run("// @struct-align: size=24 align=8 extra\n");
    ASSERT_EQ(c.diags.warnings.size(), 1u);
    EXPECT_EQ(c.diags.warnings[0].code, "ANNOTATION_PARSE_ERROR");
}

TEST(LexStage, RegularComment_NoWarning)
{
    LexCase c;
    c.run("// this is just a regular comment\n");
    EXPECT_TRUE(c.result.annotations.empty());
    EXPECT_TRUE(c.diags.warnings.empty());
}

TEST(LexStage, AtPrefixedButNotStructAlign_NoWarning)
{
    LexCase c;
    c.run("// @brief just a doxygen tag\n");
    EXPECT_TRUE(c.result.annotations.empty());
    EXPECT_TRUE(c.diags.warnings.empty());
}

// ─── String literals ─────────────────────────────────────────────────────────

TEST(LexStage, String_BodyReplacedQuotesPreserved)
{
    LexCase c;
    c.run("\"hello\"");
    EXPECT_EQ(c.result.clean_source, "\"     \"");
}

TEST(LexStage, String_WithEscapedQuote)
{
    LexCase c;
    // Runtime chars (6): "  a  \  "  b  "
    //                    0  1  2  3  4  5
    c.run("\"a\\\"b\"");
    EXPECT_EQ(c.result.clean_source.size(), 6u);
    EXPECT_EQ(c.result.clean_source[0], '"');
    EXPECT_EQ(c.result.clean_source[5], '"');
    // Body chars (positions 1..4) wiped to spaces.
    for (std::size_t k = 1; k <= 4; ++k)
        EXPECT_EQ(c.result.clean_source[k], ' ') << "pos " << k;
    EXPECT_TRUE(c.diags.errors.empty());
}

TEST(LexStage, String_BraceInsideDoesNotEscape)
{
    LexCase c;
    c.run("char* m = \"hello { world\"; int x;");
    // The `{` inside the string must be wiped — verify by checking the
    // cleaned source has no unbalanced braces in the literal area.
    auto pos = c.result.clean_source.find('{');
    EXPECT_EQ(pos, std::string::npos);
}

TEST(LexStage, String_UnterminatedAtNewline_Errors)
{
    LexCase c;
    c.run("\"oops\nmore\"");
    ASSERT_EQ(c.diags.errors.size(), 1u);
    EXPECT_EQ(c.diags.errors[0].code, "PARSE_ERROR");
}

TEST(LexStage, String_UnterminatedAtEOF_Errors)
{
    LexCase c;
    c.run("\"oops");
    ASSERT_EQ(c.diags.errors.size(), 1u);
}

TEST(LexStage, String_AllPrefixes_Recognized)
{
    for (const std::string prefix : { "", "u8", "u", "U", "L" })
    {
        const std::string src = prefix + "\"hello\"";
        LexCase c;
        c.run(src);
        // body of length 5 wiped to spaces, prefix and quotes preserved
        EXPECT_TRUE(c.diags.errors.empty()) << "prefix=" << prefix;
        std::string expected = prefix + "\"     \"";
        EXPECT_EQ(c.result.clean_source, expected) << "prefix=" << prefix;
    }
}

// ─── Raw string literals ─────────────────────────────────────────────────────

TEST(LexStage, RawString_BodyReplaced)
{
    LexCase c;
    c.run("R\"foo(hello)foo\"");
    // R " f o o ( h e l l o ) f o o "
    // 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15
    // Body chars (between `(` and `)`) wiped; everything else preserved.
    EXPECT_EQ(c.result.clean_source.size(), 16u);
    EXPECT_EQ(c.result.clean_source[0], 'R');
    EXPECT_EQ(c.result.clean_source[1], '"');
    EXPECT_EQ(c.result.clean_source[2], 'f');
    EXPECT_EQ(c.result.clean_source[5], '(');
    EXPECT_EQ(c.result.clean_source[6], ' ');  // 'h' wiped
    EXPECT_EQ(c.result.clean_source[10], ' '); // 'o' wiped
    EXPECT_EQ(c.result.clean_source[11], ')');
    EXPECT_EQ(c.result.clean_source[15], '"');
    EXPECT_TRUE(c.diags.errors.empty());
}

TEST(LexStage, RawString_PreservesNewlines)
{
    LexCase c;
    c.run("R\"x(\nline2\n)x\"");
    // Newline inside body must be preserved for line counting downstream.
    EXPECT_NE(c.result.clean_source.find('\n'), std::string::npos);
    EXPECT_TRUE(c.diags.errors.empty());
}

TEST(LexStage, RawString_WithU8Prefix)
{
    LexCase c;
    c.run("u8R\"d(body)d\"");
    EXPECT_TRUE(c.diags.errors.empty());
    EXPECT_EQ(c.result.clean_source[0], 'u');
    EXPECT_EQ(c.result.clean_source[1], '8');
    EXPECT_EQ(c.result.clean_source[2], 'R');
}

TEST(LexStage, RawString_Unterminated_Errors)
{
    LexCase c;
    c.run("R\"foo(never closes");
    ASSERT_EQ(c.diags.errors.size(), 1u);
    EXPECT_EQ(c.diags.errors[0].code, "PARSE_ERROR");
}

// ─── Char literals ───────────────────────────────────────────────────────────

TEST(LexStage, Char_BodyReplaced)
{
    LexCase c;
    c.run("'a'");
    EXPECT_EQ(c.result.clean_source, "' '");
}

TEST(LexStage, Char_EscapedSingleQuote)
{
    LexCase c;
    c.run("'\\''");
    EXPECT_EQ(c.result.clean_source.size(), 4u);
    EXPECT_EQ(c.result.clean_source[0], '\'');
    EXPECT_EQ(c.result.clean_source[3], '\'');
    EXPECT_TRUE(c.diags.errors.empty());
}

TEST(LexStage, Char_WithLPrefix)
{
    LexCase c;
    c.run("L'a'");
    EXPECT_EQ(c.result.clean_source, "L' '");
}

TEST(LexStage, Char_NumericDigitSeparator_NotMistaken)
{
    // C++14 digit separator `'` inside numeric literal must not trigger
    // char-literal handling. Boundary check (previous char is digit) saves us.
    LexCase c;
    c.run("int x = 1'000'000;");
    EXPECT_EQ(c.result.clean_source, "int x = 1'000'000;");
    EXPECT_TRUE(c.diags.errors.empty());
}

TEST(LexStage, Char_UnterminatedAtNewline_Errors)
{
    LexCase c;
    c.run("'a\n'");
    ASSERT_EQ(c.diags.errors.size(), 1u);
}

// ─── Boundary heuristic ──────────────────────────────────────────────────────

TEST(LexStage, IdentifierEndingInR_NotConfusedWithRawString)
{
    // `xR` followed by `"foo"` — the previous char `x` is identifier, so
    // the `R"` is NOT treated as raw-string prefix. This is malformed C++
    // anyway, but the lexer should not corrupt it.
    LexCase c;
    c.run("xR\"foo\"");
    // The `R` is part of identifier; `"foo"` is then a regular string.
    EXPECT_EQ(c.result.clean_source.size(), 7u);
    EXPECT_EQ(c.result.clean_source[0], 'x');
    EXPECT_EQ(c.result.clean_source[1], 'R');
    EXPECT_EQ(c.result.clean_source[2], '"');
    EXPECT_EQ(c.result.clean_source[6], '"');
}

// ─── Combined / regression-style ─────────────────────────────────────────────

TEST(LexStage, ComplexInput_AllArtefactsPresent)
{
    const std::string src = "/* file header */\n"
                            "struct S {\n"
                            "    // @struct-align: size=16 align=8\n"
                            "    OpaqueT data;\n"
                            "    const char* name = \"S{x}\"; // inline note\n"
                            "    char       sep  = '|';\n"
                            "};\n";
    LexCase c;
    c.run(src);

    EXPECT_EQ(c.result.clean_source.size(), src.size());
    ASSERT_EQ(c.result.annotations.size(), 1u);
    EXPECT_EQ(c.result.annotations[0].line, 3u);
    EXPECT_EQ(c.result.annotations[0].size, 16u);
    EXPECT_EQ(c.result.annotations[0].alignment, 8u);
    EXPECT_TRUE(c.diags.errors.empty());
    EXPECT_TRUE(c.diags.warnings.empty());

    // The string body and char body must be wiped — verify no `{` survives
    // inside the (former) string body.
    auto first_brace = c.result.clean_source.find('{');
    auto last_brace = c.result.clean_source.rfind('}');
    // Two real braces remain (struct open/close); the one inside the string
    // is wiped.
    auto count_braces = [&](char br)
    { return std::count(c.result.clean_source.begin(), c.result.clean_source.end(), br); };
    EXPECT_EQ(count_braces('{'), 1);
    EXPECT_EQ(count_braces('}'), 1);
    (void)first_brace;
    (void)last_brace;
}
