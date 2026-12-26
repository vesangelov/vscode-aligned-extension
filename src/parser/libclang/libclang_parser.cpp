#include "parser/libclang/libclang_parser.hpp"

#include "core/diagnostic.hpp"
#include "core/layout_engine.hpp"
#include "core/optimizer.hpp"
#include "core/types.hpp"

#include <algorithm>
#include <chrono>
#include <clang-c/CXCompilationDatabase.h>
#include <clang-c/Index.h>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Implementation notes (ADR-0004):
//   * Two-pass: first build StructAnalysis per type, then compute optimisation
//     in a second pass — same shape as the lightweight pipeline (ADR-0003).
//   * Bitfields: detected via clang_Cursor_isBitField; the struct is reported
//     with original layout but optimisation is suppressed (ADR-0012 v1).
//   * Source locations come from clang_getCursorLocation — already 1-based.
//   * Anonymous structs/unions: skipped with ANONYMOUS_STRUCT warning.

namespace core::parser::libclang
{

namespace fs = std::filesystem;

namespace
{

// ─── CXString RAII ───────────────────────────────────────────────────────────

class CxStr
{
public:
    explicit CxStr(CXString s) : s_(s) {}
    CxStr(const CxStr&) = delete;
    CxStr(CxStr&&) = delete;
    CxStr& operator=(const CxStr&) = delete;
    CxStr& operator=(CxStr&&) = delete;
    ~CxStr() // NOLINT(modernize-use-equals-default,hicpp-use-equals-default)
    {
        clang_disposeString(s_);
    }

    std::string str() const
    {
        const char* p = clang_getCString(s_);
        return p ? std::string(p) : std::string{};
    }

private:
    CXString s_;
};

inline std::string toString(CXString s)
{
    return CxStr(s).str();
}

inline core::Diagnostic makeDiag(std::string_view code,
                                 core::Severity sev,
                                 std::string message, // NOLINT(performance-unnecessary-value-param)
                                                      // -- sink param, std::move'd below.
                                 const std::string& file,
                                 std::size_t line = 0,
                                 std::size_t column = 0)
{
    core::Diagnostic d;
    d.code = std::string(code);
    d.severity = sev;
    d.message = std::move(message);
    d.location.file = file;
    d.location.line = line;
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

// ─── compile_commands.json discovery + arg extraction ────────────────────────

// Walk up from `start` looking for compile_commands.json in either the
// directory itself or one of the conventional build-subdirectory names.
// Stops at a `.git/` boundary or filesystem root. Returns the directory
// CONTAINING compile_commands.json (libclang's API requires this form),
// or an empty path if nothing was found.
inline fs::path findCompileCommandsDir(const fs::path& start)
{
    std::error_code ec;
    fs::path dir = start.empty() ? fs::current_path(ec) : start;
    if (!dir.is_absolute())
        dir = fs::absolute(dir, ec);

    static constexpr const char* kSubdirs[] = {
        "build", "build-debug", "build-release", "out", "cmake-build-debug", "cmake-build-release",
    };

    while (true)
    {
        if (fs::exists(dir / "compile_commands.json", ec))
            return dir;
        for (const char* sub : kSubdirs)
        {
            fs::path candidate = dir / sub;
            if (fs::exists(candidate / "compile_commands.json", ec))
                return candidate;
        }
        if (fs::exists(dir / ".git", ec) || fs::exists(dir / ".struct-align-root", ec))
            return {};
        if (!dir.has_parent_path() || dir.parent_path() == dir)
            return {};
        dir = dir.parent_path();
    }
}

// Resolve the directory libclang's CompilationDatabase API should be pointed
// at, given the user's option (which may be a file or a directory or empty).
inline fs::path resolveDbDir(const fs::path& source_file, const fs::path& user_path)
{
    std::error_code ec;
    if (!user_path.empty())
    {
        if (fs::is_directory(user_path, ec))
            return user_path;
        if (fs::exists(user_path, ec))
            return user_path.parent_path();
        // Path doesn't exist as given — fall through to auto-discovery.
    }
    return findCompileCommandsDir(source_file.parent_path());
}

// Strip args that confuse clang_parseTranslationUnit2 when fed verbatim from
// compile_commands.json (compiler binary, output flag, the input file itself).
inline std::vector<std::string> filterCompileArgs(const std::vector<std::string>& full,
                                                  const fs::path& source_file)
{
    std::vector<std::string> out;
    out.reserve(full.size());
    const std::string source_basename = source_file.filename().string();

    // Skip the first arg (compiler binary path).
    for (std::size_t i = 1; i < full.size(); ++i)
    {
        const std::string& a = full[i];
        // Skip output flag pair.
        if (a == "-o" && i + 1 < full.size())
        {
            ++i;
            continue;
        }
        // Skip compile-only flag (we're parsing, not compiling).
        if (a == "-c")
            continue;
        // Skip dependency-file flag pair.
        if ((a == "-MF" || a == "-MT" || a == "-MQ") && i + 1 < full.size())
        {
            ++i;
            continue;
        }
        if (a == "-MD" || a == "-MMD" || a == "-MP")
            continue;
        // Skip the input file (commonly at the end).
        if (fs::path(a).filename().string() == source_basename)
            continue;
        out.push_back(a);
    }
    return out;
}

// Look up compile args for `source_file` via libclang's CompilationDatabase.
// Returns the filtered arg vector on success, std::nullopt on miss.
// `out_db_path` is filled with the location used (for diagnostics).
inline std::optional<std::vector<std::string>> lookupCompileArgs(const fs::path& source_file,
                                                                 const fs::path& explicit_path,
                                                                 fs::path& out_db_path)
{
    const fs::path db_dir = resolveDbDir(source_file, explicit_path);
    if (db_dir.empty())
        return std::nullopt;

    out_db_path = db_dir / "compile_commands.json";

    CXCompilationDatabase_Error err = CXCompilationDatabase_NoError;
    CXCompilationDatabase db =
        clang_CompilationDatabase_fromDirectory(db_dir.string().c_str(), &err);
    if (err != CXCompilationDatabase_NoError || db == nullptr)
    {
        if (db)
            clang_CompilationDatabase_dispose(db);
        return std::nullopt;
    }

    // Resolve source_file to an absolute path for the lookup key.
    std::error_code ec;
    fs::path abs_source = source_file;
    if (!abs_source.is_absolute())
        abs_source = fs::absolute(abs_source, ec);

    CXCompileCommands cmds =
        clang_CompilationDatabase_getCompileCommands(db, abs_source.string().c_str());
    if (cmds == nullptr || clang_CompileCommands_getSize(cmds) == 0)
    {
        if (cmds)
            clang_CompileCommands_dispose(cmds);
        clang_CompilationDatabase_dispose(db);
        return std::nullopt;
    }

    // Take the first matching command (multiple TUs for the same file are
    // rare; if they happen we don't try to be clever about it).
    CXCompileCommand cmd = clang_CompileCommands_getCommand(cmds, 0);
    const unsigned n = clang_CompileCommand_getNumArgs(cmd);
    std::vector<std::string> raw;
    raw.reserve(n);
    for (unsigned i = 0; i < n; ++i)
        raw.push_back(toString(clang_CompileCommand_getArg(cmd, i)));

    clang_CompileCommands_dispose(cmds);
    clang_CompilationDatabase_dispose(db);

    return filterCompileArgs(raw, source_file);
}

// ─── Mapping libclang types onto our PrimitiveType ───────────────────────────

PrimitiveType mapKind(CXTypeKind kind, std::size_t size)
{
    switch (kind)
    {
    case CXType_Bool:
        return PrimitiveType::BOOL;
    case CXType_Char_S:
    case CXType_SChar:
        return PrimitiveType::CHAR;
    case CXType_Char_U:
    case CXType_UChar:
        return PrimitiveType::UCHAR;
    case CXType_Short:
        return PrimitiveType::SHORT;
    case CXType_UShort:
        return PrimitiveType::USHORT;
    case CXType_Int:
        return PrimitiveType::INT;
    case CXType_UInt:
        return PrimitiveType::UINT;
    case CXType_Long:
        return PrimitiveType::LONG;
    case CXType_ULong:
        return PrimitiveType::ULONG;
    case CXType_LongLong:
        return PrimitiveType::LONGLONG;
    case CXType_ULongLong:
        return PrimitiveType::ULONGLONG;
    case CXType_Float:
        return PrimitiveType::FLOAT;
    case CXType_Double:
        return PrimitiveType::DOUBLE;
    case CXType_LongDouble:
        return PrimitiveType::LONG_DOUBLE;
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
        case 1:
            return PrimitiveType::CHAR;
        case 2:
            return PrimitiveType::SHORT;
        case 4:
            return PrimitiveType::INT;
        case 8:
            return PrimitiveType::LONGLONG;
        default:
            return PrimitiveType::CUSTOM_TYPE;
        }
    }
}

// ─── Building EmittedLayout from libclang field data ─────────────────────────

struct FieldData
{
    std::string name;
    std::string type_spelling;
    std::size_t size;
    std::size_t alignment;
    std::size_t offset; // in bytes
    std::size_t source_line;
    std::size_t source_end_line;
    bool is_bitfield;
    PrimitiveType primitive_kind;
};

// One entry per base class on a derived struct (ADR-0012 inheritance).
// Captured straight from libclang so the v1.x model has authoritative sizes;
// the in-file cascade is not consulted in Variant B.
struct BaseSpec
{
    std::string name;
    std::size_t size;
    std::size_t alignment;
    bool is_virtual;
};

struct StructData
{
    std::string name;
    std::string qualified_name;
    std::string kind; // "struct" | "class" | "union"
    std::size_t source_line;
    std::size_t source_column;
    std::size_t total_size;
    std::size_t total_alignment;
    std::vector<FieldData> fields;
    std::vector<BaseSpec> bases;
    bool has_bitfield;
    bool has_unsized_field;
    bool has_virtual;
    bool is_polymorphic;
    bool has_inheritance;
    bool is_anonymous_or_union;
};

core::EmittedLayout buildLayout(const StructData& s)
{
    core::EmittedLayout out;
    out.total_size = s.total_size;
    out.total_alignment = s.total_alignment;
    out.useful_data_size = 0;
    out.trailing_padding = 0;

    std::size_t total_padding = 0;
    std::size_t prev_end = 0;

    out.fields.reserve(s.fields.size());
    for (std::size_t i = 0; i < s.fields.size(); ++i)
    {
        const auto& f = s.fields[i];
        const std::size_t padding_before = (f.offset >= prev_end) ? (f.offset - prev_end) : 0;
        total_padding += padding_before;
        out.useful_data_size += f.size;
        prev_end = f.offset + f.size;

        core::EmittedFieldLayout efl;
        efl.name = f.name;
        efl.type = f.type_spelling;
        efl.kind = f.is_bitfield ? "bitfield" : "primitive";
        efl.size = f.size;
        efl.alignment = f.alignment;
        efl.offset = f.offset;
        efl.padding_before = padding_before;
        efl.original_index = i;
        efl.source_line = f.source_line;
        efl.source_end_line = f.source_end_line;
        out.fields.push_back(std::move(efl));
    }

    if (s.total_size > prev_end)
    {
        out.trailing_padding = s.total_size - prev_end;
        total_padding += out.trailing_padding;
    }
    out.total_padding = total_padding;

    out.padding_percentage =
        (s.total_size > 0)
            ? (100.0 * static_cast<double>(total_padding) / static_cast<double>(s.total_size))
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
        long long size_or_err = clang_Type_getSizeOf(ty);
        long long align_or_err = clang_Type_getAlignOf(ty);
        if (ty.kind == CXType_LValueReference || ty.kind == CXType_RValueReference)
        {
            // sizeof(T&) means sizeof(T), but the member is stored as a pointer.
            CXTargetInfo target =
                clang_getTranslationUnitTargetInfo(clang_Cursor_getTranslationUnit(cursor));
            size_or_err = align_or_err = clang_TargetInfo_getPointerWidth(target) / 8;
            clang_TargetInfo_dispose(target);
        }
        const bool flexible = ty.kind == CXType_IncompleteArray;
        if (flexible)
        {
            size_or_err = 0;
            align_or_err = clang_Type_getAlignOf(clang_getArrayElementType(ty));
        }
        if (size_or_err < 0 || align_or_err < 0)
        {
            sd->has_unsized_field = true;
            return CXChildVisit_Continue; // incomplete type — skip
        }

        FieldData f;
        f.name = toString(clang_getCursorSpelling(cursor));
        f.type_spelling = toString(clang_getTypeSpelling(ty));
        f.size = static_cast<std::size_t>(size_or_err);
        f.alignment = static_cast<std::size_t>(align_or_err);
        f.is_bitfield = clang_Cursor_isBitField(cursor) != 0;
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
        const CXSourceRange extent = clang_getCursorExtent(cursor);
        unsigned first = 0, last = 0;
        clang_getSpellingLocation(clang_getRangeStart(extent), nullptr, &first, nullptr, nullptr);
        clang_getSpellingLocation(clang_getRangeEnd(extent), nullptr, &last, nullptr, nullptr);
        f.source_line = first > 0 ? first : line;
        f.source_end_line = last > 0 ? last : line;

        if (f.is_bitfield)
            sd->has_bitfield = true;

        sd->fields.push_back(std::move(f));
    }
    else if (kind == CXCursor_CXXMethod || kind == CXCursor_Destructor)
    {
        if (clang_CXXMethod_isVirtual(cursor) != 0 || clang_CXXMethod_isPureVirtual(cursor) != 0)
        {
            sd->has_virtual = true;
            sd->is_polymorphic = true;
        }
    }
    else if (kind == CXCursor_CXXBaseSpecifier)
    {
        sd->has_inheritance = true;
        BaseSpec bs{};
        bs.name = toString(clang_getCursorSpelling(cursor));
        bs.is_virtual = (clang_isVirtualBase(cursor) != 0);
        const CXType bt = clang_getCursorType(cursor);
        const long long bsize = clang_Type_getSizeOf(bt);
        const long long balign = clang_Type_getAlignOf(bt);
        bs.size = bsize > 0 ? static_cast<std::size_t>(bsize) : 0;
        bs.alignment = balign > 0 ? static_cast<std::size_t>(balign) : 0;
        sd->bases.push_back(std::move(bs));
    }

    return CXChildVisit_Continue;
}

CXChildVisitResult topLevelVisitor(CXCursor cursor, CXCursor /*parent*/, CXClientData data)
{
    auto* state = static_cast<VisitorState*>(data);
    const CXCursorKind kind = clang_getCursorKind(cursor);

    // Types from #included headers would be reported with line numbers that
    // belong to another file.
    if (clang_Location_isFromMainFile(clang_getCursorLocation(cursor)) == 0)
        return CXChildVisit_Continue;

    // Recurse into namespaces and class scopes to find nested types.
    if (kind == CXCursor_Namespace || kind == CXCursor_StructDecl || kind == CXCursor_ClassDecl ||
        kind == CXCursor_LinkageSpec)
    {
        clang_visitChildren(cursor, topLevelVisitor, state);
    }

    if (kind != CXCursor_StructDecl && kind != CXCursor_ClassDecl && kind != CXCursor_UnionDecl)
        return CXChildVisit_Continue;

    if (clang_isCursorDefinition(cursor) == 0)
        return CXChildVisit_Continue; // forward decl

    const CXType ty = clang_getCursorType(cursor);
    const long long size_or_err = clang_Type_getSizeOf(ty);
    const long long align_or_err = clang_Type_getAlignOf(ty);
    if (size_or_err < 0 || align_or_err < 0)
        return CXChildVisit_Continue; // incomplete or dependent

    StructData sd{};
    if (clang_Cursor_isAnonymous(cursor) == 0)
        sd.name = toString(clang_getCursorSpelling(cursor));
    if (sd.name.empty())
        return CXChildVisit_Continue; // reported as a member of its parent
    sd.qualified_name = toString(clang_getCursorDisplayName(cursor));
    sd.kind = (kind == CXCursor_ClassDecl)   ? "class"
              : (kind == CXCursor_UnionDecl) ? "union"
                                             : "struct";
    sd.total_size = static_cast<std::size_t>(size_or_err);
    sd.total_alignment = static_cast<std::size_t>(align_or_err);
    sd.is_anonymous_or_union = sd.name.empty() || kind == CXCursor_UnionDecl;

    CXSourceLocation loc = clang_getCursorLocation(cursor);
    unsigned line = 0, col = 0;
    clang_getSpellingLocation(loc, nullptr, &line, &col, nullptr);
    sd.source_line = line;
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
        const CXSourceLocation where = clang_getDiagnosticLocation(diag);
        const bool in_main_file = clang_Location_isFromMainFile(where) != 0;
        std::string msg =
            toString(clang_formatDiagnostic(diag, clang_defaultDiagnosticDisplayOptions()));

        CXSourceLocation loc = clang_getDiagnosticLocation(diag);
        unsigned line = 0, col = 0;
        // The message already names the header; its line is meaningless here.
        if (in_main_file)
            clang_getSpellingLocation(loc, nullptr, &line, &col, nullptr);

        core::Severity our_sev = core::Severity::Warning;
        std::string_view code = core::diag::PARSE_ERROR;
        if (sev == CXDiagnostic_Error || sev == CXDiagnostic_Fatal)
        {
            our_sev = core::Severity::Error;
            out.errors.push_back(makeDiag(code, our_sev, std::move(msg), file, line, col));
        }
        else if (sev == CXDiagnostic_Warning)
        {
            our_sev = core::Severity::Warning;
            out.warnings.push_back(makeDiag(code, our_sev, std::move(msg), file, line, col));
        }

        clang_disposeDiagnostic(diag);
    }
}

// For a derived struct with single non-virtual inheritance (ADR-0012 v1.x),
// synthesise a `__base` field carrying the base's libclang-reported size
// and alignment. libclang already accounts for the base in field offsets
// and total_size, so the synthetic field slots in at offset 0 without any
// adjustment to the other numbers. Multi/virtual/polymorphic-combo cases
// are left to the exclude-rule + warning path below.
void injectBaseIfSimpleInheritance(StructData& sd)
{
    if (sd.bases.size() != 1 || sd.bases[0].is_virtual || sd.is_polymorphic)
        return;
    const BaseSpec& base = sd.bases[0];
    if (base.size == 0 || base.alignment == 0)
        return;
    FieldData b{};
    // The tail padding of a non-POD base may hold our own first member, and an
    // empty base takes no space at all.
    std::size_t base_size = base.size;
    if (!sd.fields.empty())
        base_size = std::min(base_size, sd.fields.front().offset);
    b.name = "__base";
    b.type_spelling = base.name;
    b.size = base_size;
    b.alignment = base.alignment;
    b.offset = 0;
    b.source_line = b.source_end_line = sd.source_line;
    b.is_bitfield = false;
    b.primitive_kind = PrimitiveType::CUSTOM_TYPE;
    sd.fields.insert(sd.fields.begin(), std::move(b));
}

// For polymorphic structs the C++ ABI puts a vtable pointer at offset 0
// (ADR-0012). libclang reports the *real* fields with offsets that already
// skip past it but never enumerates the vptr itself. We synthesise a
// matching FieldData so downstream layout/optimisation math is honest.
// Total size + alignment from libclang already include the vtable, so we
// do NOT bump them here.
void injectVtableIfPolymorphic(StructData& sd, TargetPlatform platform)
{
    if (!sd.is_polymorphic)
        return;
    const TypeInfo ptr = getTypeInfo(PrimitiveType::POINTER, platform);
    FieldData v{};
    v.name = "__vtable_ptr";
    v.type_spelling = "void*";
    v.size = ptr.size;
    v.alignment = ptr.alignment;
    v.offset = 0;
    v.source_line = v.source_end_line = sd.source_line;
    v.is_bitfield = false;
    v.primitive_kind = PrimitiveType::POINTER;
    sd.fields.insert(sd.fields.begin(), std::move(v));
}

void applyOptimisation(const StructData& sd, core::StructAnalysis& sa, const core::Config& cfg)
{
    // `is_polymorphic` no longer excludes — v1.x models the vtable as a
    // pinned field synthesised before this point. Single non-virtual
    // inheritance is also optimisable now (synthetic __base field is
    // injected upstream). Multi/virtual inheritance and polymorphic+
    // inheritance still exclude — those are v2.0 territory (ADR-0012).
    const bool inheritance_optimizable =
        !sd.has_inheritance || (sd.bases.size() == 1 && !sd.bases[0].is_virtual &&
                                !sd.is_polymorphic && sd.bases[0].size > 0);
    const bool exclude = sd.has_bitfield || sd.has_unsized_field || sd.is_anonymous_or_union ||
                         !inheritance_optimizable;
    if (exclude)
        return;

    // Build FieldInfo list for the layout engine (already-resolved sizes).
    // sd.fields[0] is the synthesised __base when inheriting, OR the vtable
    // when polymorphic (mutually exclusive in v1.x); flag whichever is
    // present as pinned so the optimizer keeps it at offset 0.
    std::vector<FieldInfo> fi;
    fi.reserve(sd.fields.size());
    for (std::size_t i = 0; i < sd.fields.size(); ++i)
    {
        const auto& f = sd.fields[i];
        FieldInfo info;
        info.name = f.name;
        info.type = f.primitive_kind;
        info.type_info = { f.size, f.alignment };
        info.original_index = i;
        info.is_pinned_last = (f.size == 0 && i + 1 == sd.fields.size() && i > 0);
        info.is_pinned = (i == 0 && (f.name == "__vtable_ptr" || f.name == "__base"));
        fi.push_back(std::move(info));
    }

    // Our layout model must reproduce what clang computed. If it doesn't, the
    // struct uses something we don't model (packing, [[no_unique_address]],
    // reused tail padding…) and a suggested order could be wrong.
    std::size_t max_align = 1;
    for (const auto& f : fi)
        max_align = std::max(max_align, f.type_info.alignment);
    const std::size_t min_align = std::max(max_align, sd.total_alignment);
    OptimizationResult opt = optimizeLayout(sd.name, fi, cfg.platform, min_align);
    bool model_matches = opt.original.total_size == sd.total_size;
    for (std::size_t i = 0; i < fi.size() && model_matches; ++i)
        model_matches = opt.original.fields[i].offset == sd.fields[i].offset;
    if (!model_matches)
        return;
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
    out.total_size = opt.optimized.total_size;
    out.total_alignment = opt.optimized.total_alignment;
    out.total_padding = opt.optimized.total_padding;
    out.useful_data_size = opt.optimized.useful_data_size;
    out.trailing_padding = opt.optimized.trailing_padding;
    out.padding_percentage = (opt.optimized.total_size > 0)
                                 ? (100.0 * static_cast<double>(opt.optimized.total_padding) /
                                    static_cast<double>(opt.optimized.total_size))
                                 : 0.0;
    for (const auto& f : opt.optimized.fields)
    {
        core::EmittedFieldLayout efl;
        efl.name = f.name;
        const FieldData& source = sd.fields[f.original_index];
        efl.type = source.type_spelling;
        efl.source_line = source.source_line;
        efl.source_end_line = source.source_end_line;
        // Synthetic fields kept their names through the optimizer (they're
        // pinned), so the name check is a reliable distinguisher.
        efl.kind =
            (f.name == "__vtable_ptr") ? "vtable" : (f.name == "__base" ? "base" : "primitive");
        efl.size = f.size;
        efl.alignment = f.alignment;
        efl.offset = f.offset;
        efl.padding_before = f.padding_before;
        efl.original_index = f.original_index;
        out.fields.push_back(std::move(efl));
    }
    sa.optimized = std::move(out);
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
                               const core::Config& config,
                               const ParseFileOptions& options)
{
    core::AnalysisResult result;
    result.generator.variant = "libclang";
    result.platform = std::string(toString(config.platform));
    result.input.file = path.string();
    result.input.analyzed_at = isoTimestampNow();

    // ─── libclang setup ─────────────────────────────────────────────────────
    CXIndex index = clang_createIndex(/*excludeDeclarationsFromPCH=*/0,
                                      /*displayDiagnostics=*/0);

    // ─── compile_commands.json lookup (Phase 4.2) ───────────────────────────
    // Args precedence: DB-provided args → user-provided extra_args → trailing
    // defaults if DB is missing (so a `-std=c++20` fallback always applies).
    std::vector<std::string> db_args;
    fs::path db_path;
    if (!options.no_compile_db)
    {
        if (auto found = lookupCompileArgs(path, options.compile_commands_path, db_path))
        {
            db_args = std::move(*found);
        }
        else
        {
            result.warnings.push_back(
                makeDiag(core::diag::COMPILE_DB_MISSING,
                         core::Severity::Warning,
                         "no compile_commands.json found; using default `-std=c++20`",
                         path.string()));
        }
    }

    // Assemble the final arg vector. Keep storage in a std::vector<std::string>
    // so the c_str() pointers stay valid for the libclang call.
    std::vector<std::string> arg_storage;
    arg_storage.reserve(db_args.size() + options.extra_args.size() + 4);

    if (db_args.empty())
    {
        // Pure fallback path — set sensible defaults.
        const bool is_c = path.extension() == ".c";
        arg_storage.emplace_back(is_c ? "-std=gnu17" : "-std=c++20");
        arg_storage.emplace_back("-x");
        arg_storage.emplace_back(is_c ? "c" : "c++");
    }
    else
    {
        for (auto& a : db_args)
            arg_storage.push_back(std::move(a));
    }
    for (const auto& a : options.extra_args)
        arg_storage.push_back(a);

    // libclang computes sizes for its target, which defaults to the host.
    const bool has_target =
        std::any_of(arg_storage.begin(),
                    arg_storage.end(),
                    [](const std::string& a)
                    { return a.rfind("--target", 0) == 0 || a == "-target" || a == "-m32"; });
    if (!has_target)
    {
#if defined(_WIN32)
        constexpr TargetPlatform kHost = TargetPlatform::X86_64_WINDOWS;
#else
        constexpr TargetPlatform kHost = TargetPlatform::X86_64_LINUX;
#endif
        if (config.platform != kHost)
            arg_storage.emplace_back(config.platform == TargetPlatform::X86_64_WINDOWS
                                         ? "--target=x86_64-pc-windows-msvc"
                                     : config.platform == TargetPlatform::X86_32
                                         ? "--target=i386-pc-linux-gnu"
                                         : "--target=x86_64-pc-linux-gnu");
    }

    std::vector<const char*> args;
    args.reserve(arg_storage.size());
    for (const auto& a : arg_storage)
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
        CXTranslationUnit_DetailedPreprocessingRecord | CXTranslationUnit_KeepGoing,
        &tu);

    const auto elapsed = std::chrono::steady_clock::now() - t_start;
    const auto elapsed_s = std::chrono::duration_cast<std::chrono::seconds>(elapsed).count();
    if (static_cast<std::size_t>(elapsed_s) > options.timeout_seconds)
    {
        result.warnings.push_back(makeDiag(
            core::diag::TIMEOUT,
            core::Severity::Warning,
            "libclang parse exceeded " + std::to_string(options.timeout_seconds) + "s soft budget",
            path.string()));
    }

    if (err != CXError_Success || tu == nullptr)
    {
        result.errors.push_back(makeDiag(core::diag::PARSE_ERROR,
                                         core::Severity::Error,
                                         "libclang failed to parse translation unit (code " +
                                             std::to_string(static_cast<int>(err)) + ")",
                                         path.string()));
        if (tu)
            clang_disposeTranslationUnit(tu);
        clang_disposeIndex(index);
        return result;
    }

    // ─── Diagnostics from clang itself (parse errors, etc.) ────────────────
    collectClangDiagnostics(tu, path.string(), result);

    // ─── Inclusions (for cache invalidation in parse_cache.hpp) ────────────
    if (options.out_inclusions != nullptr)
    {
        options.out_inclusions->clear();
        struct InclusionsCtx
        {
            std::vector<fs::path>* out;
            std::string self_canonical;
        };
        std::error_code inc_ec;
        InclusionsCtx ctx{ options.out_inclusions, fs::weakly_canonical(path, inc_ec).string() };
        clang_getInclusions(
            tu,
            [](CXFile included_file,
               CXSourceLocation* /*inclusion_stack*/,
               unsigned /*include_len*/,
               CXClientData data)
            {
                auto* c = static_cast<InclusionsCtx*>(data);
                CxStr name(clang_getFileName(included_file));
                const std::string s = name.str();
                if (s.empty())
                    return;
                std::error_code lec;
                const std::string canonical = fs::weakly_canonical(s, lec).string();
                // Skip the input file itself — caller already tracks its mtime.
                if (canonical == c->self_canonical)
                    return;
                c->out->emplace_back(canonical);
            },
            &ctx);
    }

    // ─── Walk the AST, collect struct/class/union ──────────────────────────
    VisitorState state;
    state.filename = path.string();

    CXCursor root = clang_getTranslationUnitCursor(tu);
    clang_visitChildren(root, topLevelVisitor, &state);

    // ─── Build StructAnalysis for each ─────────────────────────────────────
    for (auto& sd : state.structs)
    {
        // Synthesise __base for the (single, non-virtual, non-polymorphic)
        // inheritance case AND/OR the vtable pointer for polymorphic
        // structs *before* we build layouts so both `sa.original` and the
        // optimizer see a consistent field list (ADR-0012).
        injectBaseIfSimpleInheritance(sd);
        injectVtableIfPolymorphic(sd, config.platform);

        core::StructAnalysis sa;
        sa.name = sd.name;
        if (!sd.qualified_name.empty() && sd.qualified_name != sd.name)
            sa.qualified_name = sd.qualified_name;
        sa.kind = sd.kind;
        sa.source_location.file = path.string();
        sa.source_location.line = sd.source_line;
        sa.source_location.column = sd.source_column;
        sa.original = buildLayout(sd);
        sa.is_partial = sd.has_unsized_field;
        // buildLayout marks every field as "primitive"; relabel the
        // synthetic vtable / base so JSON consumers can recognise them.
        if (!sa.original.fields.empty())
        {
            auto& f0 = sa.original.fields.front();
            if (f0.name == "__vtable_ptr")
                f0.kind = "vtable";
            else if (f0.name == "__base")
                f0.kind = "base";
        }

        // Per-struct diagnostics that mirror Variant A behaviour.
        if (sd.has_bitfield)
            result.warnings.push_back(
                makeDiag(core::diag::BITFIELD_DETECTED,
                         core::Severity::Warning,
                         "struct '" + sd.name + "' has bitfield(s); reorder suppressed",
                         path.string(),
                         sd.source_line));
        if (sd.is_polymorphic)
            result.warnings.push_back(makeDiag(
                core::diag::VIRTUAL_METHOD_DETECTED,
                core::Severity::Warning,
                "struct '" + sd.name +
                    "' is polymorphic; layout includes a synthesised vtable pointer at offset 0",
                path.string(),
                sd.source_line));
        if (sd.has_inheritance)
        {
            const bool is_single_non_virtual = (sd.bases.size() == 1) && !sd.bases[0].is_virtual;
            if (!is_single_non_virtual || sd.is_polymorphic)
            {
                std::string msg = "Struct '" + sd.name + "' uses ";
                if (sd.bases.size() > 1)
                    msg += "multiple inheritance";
                else if (!sd.bases.empty() && sd.bases[0].is_virtual)
                    msg += "virtual inheritance";
                else
                    msg += "polymorphism combined with inheritance";
                msg += " — layout not modeled (ADR-0012 v2.0)";
                result.warnings.push_back(makeDiag(core::diag::INHERITANCE_UNSUPPORTED,
                                                   core::Severity::Warning,
                                                   std::move(msg),
                                                   path.string(),
                                                   sd.source_line));
            }
            // Single non-virtual, non-polymorphic: modeled silently — the
            // synthetic __base field in the JSON is the user-facing signal.
        }

        applyOptimisation(sd, sa, config);
        result.structs.push_back(std::move(sa));
    }

    clang_disposeTranslationUnit(tu);
    clang_disposeIndex(index);
    return result;
}

} // namespace core::parser::libclang
