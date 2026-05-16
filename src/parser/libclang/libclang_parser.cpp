#include "parser/libclang/libclang_parser.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <clang-c/Index.h>

#include "core/diagnostic.hpp"
#include "core/layout_engine.hpp"
#include "core/optimizer.hpp"
#include "core/types.hpp"

// Implementation notes (ADR-0004):
//   * Two-pass: first build StructAnalysis per type, then compute optimisation
//     in a second pass — same shape as the lightweight pipeline (ADR-0003).
//   * Bitfields: detected via clang_Cursor_isBitField; the struct is reported
//     with original layout but optimisation is suppressed (ADR-0012 v1).
//   * Source locations come from clang_getCursorLocation — already 1-based.
//   * Anonymous structs/unions: skipped with ANONYMOUS_STRUCT warning.

namespace core::parser::libclang
{

namespace
{

// ─── CXString RAII ───────────────────────────────────────────────────────────

class CxStr
{
public:
    explicit CxStr(CXString s) : s_(s) {}
    CxStr(const CxStr&)            = delete;
    CxStr(CxStr&&)                 = delete;
    CxStr& operator=(const CxStr&) = delete;
    CxStr& operator=(CxStr&&)      = delete;
    ~CxStr() { clang_disposeString(s_); }

    std::string str() const
    {
        const char* p = clang_getCString(s_);
        return p ? std::string(p) : std::string{};
    }

private:
    CXString s_;
};

inline std::string toString(CXString s) { return CxStr(s).str(); }

inline core::Diagnostic makeDiag(std::string_view code,
                                 core::Severity   sev,
                                 std::string      message,
                                 const std::string& file,
                                 std::size_t      line   = 0,
                                 std::size_t      column = 0)
{
    core::Diagnostic d;
    d.code            = std::string(code);
    d.severity        = sev;
    d.message         = std::move(message);
    d.location.file   = file;
    d.location.line   = line;
    d.location.column = column;
    return d;
}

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

// ─── Mapping libclang types onto our PrimitiveType ───────────────────────────

PrimitiveType mapKind(CXTypeKind kind, std::size_t size)
{
    switch (kind)
    {
        case CXType_Bool:        return PrimitiveType::BOOL;
        case CXType_Char_S:
        case CXType_SChar:       return PrimitiveType::CHAR;
        case CXType_Char_U:
        case CXType_UChar:       return PrimitiveType::UCHAR;
        case CXType_Short:       return PrimitiveType::SHORT;
        case CXType_UShort:      return PrimitiveType::USHORT;
        case CXType_Int:         return PrimitiveType::INT;
        case CXType_UInt:        return PrimitiveType::UINT;
        case CXType_Long:        return PrimitiveType::LONG;
        case CXType_ULong:       return PrimitiveType::ULONG;
        case CXType_LongLong:    return PrimitiveType::LONGLONG;
        case CXType_ULongLong:   return PrimitiveType::ULONGLONG;
        case CXType_Float:       return PrimitiveType::FLOAT;
        case CXType_Double:      return PrimitiveType::DOUBLE;
        case CXType_LongDouble:  return PrimitiveType::LONG_DOUBLE;
        case CXType_Pointer:
        case CXType_LValueReference:
        case CXType_RValueReference:
        case CXType_BlockPointer:
        case CXType_MemberPointer:
            return PrimitiveType::POINTER;
        default:
            // Best-effort: map by size for unrecognised types (enums,
            // typedef-to-primitive, etc.).
            switch (size)
            {
                case 1:  return PrimitiveType::CHAR;
                case 2:  return PrimitiveType::SHORT;
                case 4:  return PrimitiveType::INT;
                case 8:  return PrimitiveType::LONGLONG;
                default: return PrimitiveType::CUSTOM_TYPE;
            }
    }
}

// ─── Building EmittedLayout from libclang field data ─────────────────────────

struct FieldData
{
    std::string   name;
    std::string   type_spelling;
    std::size_t   size;
    std::size_t   alignment;
    std::size_t   offset;        // in bytes
    std::size_t   source_line;
    bool          is_bitfield;
    PrimitiveType primitive_kind;
};

struct StructData
{
    std::string             name;
    std::string             qualified_name;
    std::string             kind;           // "struct" | "class" | "union"
    std::size_t             source_line;
    std::size_t             source_column;
    std::size_t             total_size;
    std::size_t             total_alignment;
    std::vector<FieldData>  fields;
    bool                    has_bitfield;
    bool                    has_virtual;
    bool                    is_polymorphic;
    bool                    has_inheritance;
    bool                    is_anonymous_or_union;
};

core::EmittedLayout buildLayout(const StructData& s)
{
    core::EmittedLayout out;
    out.total_size       = s.total_size;
    out.total_alignment  = s.total_alignment;
    out.useful_data_size = 0;
    out.trailing_padding = 0;

    std::size_t total_padding = 0;
    std::size_t prev_end      = 0;

    out.fields.reserve(s.fields.size());
    for (std::size_t i = 0; i < s.fields.size(); ++i)
    {
        const auto& f = s.fields[i];
        const std::size_t padding_before =
            (f.offset >= prev_end) ? (f.offset - prev_end) : 0;
        total_padding       += padding_before;
        out.useful_data_size += f.size;
        prev_end             = f.offset + f.size;

        core::EmittedFieldLayout efl;
        efl.name           = f.name;
        efl.type           = f.type_spelling;
        efl.kind           = f.is_bitfield ? "bitfield" : "primitive";
        efl.size           = f.size;
        efl.alignment      = f.alignment;
        efl.offset         = f.offset;
        efl.padding_before = padding_before;
        efl.original_index = i;
        efl.source_line    = f.source_line;
        out.fields.push_back(std::move(efl));
    }

    if (s.total_size > prev_end)
    {
        out.trailing_padding = s.total_size - prev_end;
        total_padding       += out.trailing_padding;
    }
    out.total_padding = total_padding;

    out.padding_percentage = (s.total_size > 0)
        ? (100.0 * static_cast<double>(total_padding)
           / static_cast<double>(s.total_size))
        : 0.0;

    return out;
}

// ─── Cursor visitor — collects struct/class/union decls + fields ─────────────

struct VisitorState
{
    std::vector<StructData> structs;
    std::vector<core::Diagnostic> warnings;
    std::string filename;
};

CXChildVisitResult fieldVisitor(CXCursor cursor, CXCursor /*parent*/, CXClientData data)
{
    auto* sd = static_cast<StructData*>(data);
    const CXCursorKind kind = clang_getCursorKind(cursor);

    if (kind == CXCursor_FieldDecl)
    {
        const CXType ty = clang_getCursorType(cursor);
        const long long size_or_err  = clang_Type_getSizeOf(ty);
        const long long align_or_err = clang_Type_getAlignOf(ty);
        if (size_or_err < 0 || align_or_err < 0)
            return CXChildVisit_Continue; // incomplete type — skip

        FieldData f;
        f.name           = toString(clang_getCursorSpelling(cursor));
        f.type_spelling  = toString(clang_getTypeSpelling(ty));
        f.size           = static_cast<std::size_t>(size_or_err);
        f.alignment      = static_cast<std::size_t>(align_or_err);
        f.is_bitfield    = clang_Cursor_isBitField(cursor) != 0;
        f.primitive_kind = mapKind(ty.kind, f.size);

        // Offset comes from the PARENT (struct) declaration.
        const long long bit_offset = clang_Cursor_getOffsetOfField(cursor);
        if (bit_offset < 0)
            return CXChildVisit_Continue;
        f.offset = static_cast<std::size_t>(bit_offset / 8);

        // Source line.
        CXSourceLocation loc = clang_getCursorLocation(cursor);
        unsigned line = 0, col = 0;
        clang_getSpellingLocation(loc, nullptr, &line, &col, nullptr);
        f.source_line = line;

        if (f.is_bitfield) sd->has_bitfield = true;

        sd->fields.push_back(std::move(f));
    }
    else if (kind == CXCursor_CXXMethod)
    {
        if (clang_CXXMethod_isVirtual(cursor) != 0
            || clang_CXXMethod_isPureVirtual(cursor) != 0)
        {
            sd->has_virtual = true;
            sd->is_polymorphic = true;
        }
    }
    else if (kind == CXCursor_CXXBaseSpecifier)
    {
        sd->has_inheritance = true;
    }

    return CXChildVisit_Continue;
}

CXChildVisitResult topLevelVisitor(CXCursor cursor, CXCursor /*parent*/, CXClientData data)
{
    auto* state = static_cast<VisitorState*>(data);
    const CXCursorKind kind = clang_getCursorKind(cursor);

    // Recurse into namespaces and class scopes to find nested types.
    if (kind == CXCursor_Namespace || kind == CXCursor_StructDecl
        || kind == CXCursor_ClassDecl)
    {
        clang_visitChildren(cursor, topLevelVisitor, state);
    }

    if (kind != CXCursor_StructDecl && kind != CXCursor_ClassDecl
        && kind != CXCursor_UnionDecl)
        return CXChildVisit_Continue;

    if (clang_isCursorDefinition(cursor) == 0)
        return CXChildVisit_Continue; // forward decl

    const CXType ty = clang_getCursorType(cursor);
    const long long size_or_err  = clang_Type_getSizeOf(ty);
    const long long align_or_err = clang_Type_getAlignOf(ty);
    if (size_or_err < 0 || align_or_err < 0)
        return CXChildVisit_Continue; // incomplete or dependent

    StructData sd{};
    sd.name            = toString(clang_getCursorSpelling(cursor));
    sd.qualified_name  = toString(clang_getCursorDisplayName(cursor));
    sd.kind            = (kind == CXCursor_ClassDecl)  ? "class"
                       : (kind == CXCursor_UnionDecl)  ? "union"
                                                       : "struct";
    sd.total_size      = static_cast<std::size_t>(size_or_err);
    sd.total_alignment = static_cast<std::size_t>(align_or_err);
    sd.is_anonymous_or_union =
        sd.name.empty() || kind == CXCursor_UnionDecl;

    CXSourceLocation loc = clang_getCursorLocation(cursor);
    unsigned line = 0, col = 0;
    clang_getSpellingLocation(loc, nullptr, &line, &col, nullptr);
    sd.source_line   = line;
    sd.source_column = col;

    clang_visitChildren(cursor, fieldVisitor, &sd);

    state->structs.push_back(std::move(sd));
    return CXChildVisit_Continue;
}

void collectClangDiagnostics(CXTranslationUnit tu,
                              const std::string& file,
                              core::AnalysisResult& out)
{
    const unsigned n = clang_getNumDiagnostics(tu);
    for (unsigned i = 0; i < n; ++i)
    {
        CXDiagnostic diag = clang_getDiagnostic(tu, i);
        const CXDiagnosticSeverity sev = clang_getDiagnosticSeverity(diag);
        std::string msg = toString(clang_formatDiagnostic(diag,
            clang_defaultDiagnosticDisplayOptions()));

        CXSourceLocation loc = clang_getDiagnosticLocation(diag);
        unsigned line = 0, col = 0;
        clang_getSpellingLocation(loc, nullptr, &line, &col, nullptr);

        core::Severity our_sev = core::Severity::Warning;
        std::string_view code = core::diag::PARSE_ERROR;
        if (sev == CXDiagnostic_Error || sev == CXDiagnostic_Fatal)
        {
            our_sev = core::Severity::Error;
            out.errors.push_back(makeDiag(code, our_sev, std::move(msg),
                                          file, line, col));
        }
        else if (sev == CXDiagnostic_Warning)
        {
            our_sev = core::Severity::Warning;
            out.warnings.push_back(makeDiag(code, our_sev, std::move(msg),
                                            file, line, col));
        }

        clang_disposeDiagnostic(diag);
    }
}

void applyOptimisation(const StructData& sd,
                       core::StructAnalysis& sa,
                       const core::Config& cfg)
{
    const bool exclude =
           sd.has_bitfield
        || sd.has_virtual
        || sd.is_polymorphic
        || sd.has_inheritance
        || sd.is_anonymous_or_union;
    if (exclude) return;

    // Build FieldInfo list for the layout engine (already-resolved sizes).
    std::vector<FieldInfo> fi;
    fi.reserve(sd.fields.size());
    for (std::size_t i = 0; i < sd.fields.size(); ++i)
    {
        const auto& f = sd.fields[i];
        FieldInfo info;
        info.name           = f.name;
        info.type           = f.primitive_kind;
        info.type_info      = {f.size, f.alignment};
        info.original_index = i;
        fi.push_back(std::move(info));
    }

    OptimizationResult opt = optimizeLayout(sd.name, fi, cfg.platform);
    if (opt.bytes_saved == 0)
    {
        sa.is_already_optimal = true;
        return;
    }

    const double padding_pct = sa.original.padding_percentage;
    if (padding_pct < cfg.output.padding_percentage_threshold)
    {
        sa.is_already_optimal = false;
        return;
    }

    // Build optimised EmittedLayout directly from opt.optimized.
    core::EmittedLayout out;
    out.total_size       = opt.optimized.total_size;
    out.total_alignment  = opt.optimized.total_alignment;
    out.total_padding    = opt.optimized.total_padding;
    out.useful_data_size = opt.optimized.useful_data_size;
    out.trailing_padding = opt.optimized.trailing_padding;
    out.padding_percentage = (opt.optimized.total_size > 0)
        ? (100.0 * static_cast<double>(opt.optimized.total_padding)
           / static_cast<double>(opt.optimized.total_size))
        : 0.0;
    for (const auto& f : opt.optimized.fields)
    {
        core::EmittedFieldLayout efl;
        efl.name           = f.name;
        efl.type           = std::string(toString(f.type));
        efl.kind           = "primitive";
        efl.size           = f.size;
        efl.alignment      = f.alignment;
        efl.offset         = f.offset;
        efl.padding_before = f.padding_before;
        efl.original_index = f.original_index;
        out.fields.push_back(std::move(efl));
    }
    sa.optimized   = std::move(out);
    sa.bytes_saved = opt.bytes_saved;
    sa.is_already_optimal = false;

    std::vector<std::string> order;
    order.reserve(opt.optimized_fields.size());
    for (const auto& f : opt.optimized_fields)
        order.push_back(f.name);
    sa.suggested_order = std::move(order);
}

} // namespace

std::string libclangVersion()
{
    return toString(clang_getClangVersion());
}

core::AnalysisResult parseFile(const std::filesystem::path& path,
                               const core::Config&          config,
                               const ParseFileOptions&      options)
{
    core::AnalysisResult result;
    result.generator.variant = "libclang";
    result.platform          = std::string(toString(config.platform));
    result.input.file        = path.string();
    result.input.analyzed_at = isoTimestampNow();

    // ─── libclang setup ─────────────────────────────────────────────────────
    CXIndex index = clang_createIndex(/*excludeDeclarationsFromPCH=*/0,
                                       /*displayDiagnostics=*/0);

    // Default args ensure C++20 mode (matches the project's standard).
    std::vector<const char*> args;
    args.reserve(options.extra_args.size() + 4);
    args.push_back("-std=c++20");
    args.push_back("-x");
    args.push_back("c++");
    for (const auto& a : options.extra_args)
        args.push_back(a.c_str());

    const auto t_start = std::chrono::steady_clock::now();

    CXTranslationUnit tu = nullptr;
    const CXErrorCode err = clang_parseTranslationUnit2(
        index,
        path.string().c_str(),
        args.data(),
        static_cast<int>(args.size()),
        /*unsavedFiles=*/nullptr,
        /*numUnsavedFiles=*/0,
        CXTranslationUnit_DetailedPreprocessingRecord
            | CXTranslationUnit_KeepGoing,
        &tu);

    const auto elapsed = std::chrono::steady_clock::now() - t_start;
    const auto elapsed_s = std::chrono::duration_cast<std::chrono::seconds>(elapsed).count();
    if (static_cast<std::size_t>(elapsed_s) > options.timeout_seconds)
    {
        result.warnings.push_back(makeDiag(
            core::diag::TIMEOUT, core::Severity::Warning,
            "libclang parse exceeded " + std::to_string(options.timeout_seconds)
                + "s soft budget",
            path.string()));
    }

    if (err != CXError_Success || tu == nullptr)
    {
        result.errors.push_back(makeDiag(
            core::diag::PARSE_ERROR, core::Severity::Error,
            "libclang failed to parse translation unit (code "
                + std::to_string(static_cast<int>(err)) + ")",
            path.string()));
        if (tu) clang_disposeTranslationUnit(tu);
        clang_disposeIndex(index);
        return result;
    }

    // ─── Diagnostics from clang itself (parse errors, etc.) ────────────────
    collectClangDiagnostics(tu, path.string(), result);

    // ─── Walk the AST, collect struct/class/union ──────────────────────────
    VisitorState state;
    state.filename = path.string();

    CXCursor root = clang_getTranslationUnitCursor(tu);
    clang_visitChildren(root, topLevelVisitor, &state);

    // ─── Build StructAnalysis for each ─────────────────────────────────────
    for (const auto& sd : state.structs)
    {
        core::StructAnalysis sa;
        sa.name                = sd.name;
        if (!sd.qualified_name.empty() && sd.qualified_name != sd.name)
            sa.qualified_name = sd.qualified_name;
        sa.kind                = sd.kind;
        sa.source_location.file   = path.string();
        sa.source_location.line   = sd.source_line;
        sa.source_location.column = sd.source_column;
        sa.original            = buildLayout(sd);

        // Per-struct diagnostics that mirror Variant A behaviour.
        if (sd.has_bitfield)
            result.warnings.push_back(makeDiag(
                core::diag::BITFIELD_DETECTED, core::Severity::Warning,
                "struct '" + sd.name + "' has bitfield(s); reorder suppressed",
                path.string(), sd.source_line));
        if (sd.is_polymorphic)
            result.warnings.push_back(makeDiag(
                core::diag::VIRTUAL_METHOD_DETECTED, core::Severity::Warning,
                "struct '" + sd.name + "' is polymorphic; reorder suppressed",
                path.string(), sd.source_line));
        if (sd.has_inheritance)
            result.warnings.push_back(makeDiag(
                core::diag::INHERITANCE_IGNORED, core::Severity::Warning,
                "struct '" + sd.name + "' inherits; reorder of own fields not suggested",
                path.string(), sd.source_line));

        applyOptimisation(sd, sa, config);
        result.structs.push_back(std::move(sa));
    }

    clang_disposeTranslationUnit(tu);
    clang_disposeIndex(index);
    return result;
}

} // namespace core::parser::libclang
