#pragma once

#include "core/analysis_result.hpp"
#include "core/diagnostic.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

// Reporter — ADR-0003 §"Implementation rules for the Developer".
//
// Hand-rolled serializers (no external JSON library in core) so the WASM
// build stays lean. Locale-independent throughout (`.` decimal separator,
// stable key ordering, deterministic output). Both `toJson` and `toText`
// take a fully-populated AnalysisResult and produce a single string.

namespace core
{

namespace detail
{

inline std::string escapeJsonString(std::string_view s)
{
    std::string out;
    out.reserve(s.size() + 2);
    for (char ch : s)
    {
        const auto uc = static_cast<unsigned char>(ch);
        switch (ch)
        {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (uc < 0x20)
            {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<int>(uc));
                out += buf;
            }
            else
            {
                out += ch;
            }
        }
    }
    return out;
}

inline std::string formatDouble2(double v)
{
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.2f", v);
    return std::string(buf);
}

inline std::string severityString(Severity s)
{
    switch (s)
    {
    case Severity::Info:
        return "info";
    case Severity::Warning:
        return "warning";
    case Severity::Error:
        return "error";
    }
    return "warning";
}

// ─── JSON emitter ─────────────────────────────────────────────────────────────

class JsonWriter
{
public:
    std::string take()
    {
        return std::move(buf_);
    }

    void beginObject()
    {
        writeSeparator();
        buf_ += '{';
        stack_.push_back({ false, false });
    }
    void beginObject(std::string_view key)
    {
        writeSeparator();
        buf_ += '"';
        buf_ += escapeJsonString(key);
        buf_ += "\":{";
        stack_.push_back({ false, false });
    }
    void endObject()
    {
        buf_ += '}';
        if (!stack_.empty())
            stack_.pop_back();
    }

    void beginArray(std::string_view key)
    {
        writeSeparator();
        buf_ += '"';
        buf_ += escapeJsonString(key);
        buf_ += "\":[";
        stack_.push_back({ true, false });
    }
    void endArray()
    {
        buf_ += ']';
        if (!stack_.empty())
            stack_.pop_back();
    }

    void rawKey(std::string_view key, std::string_view raw_value)
    {
        writeSeparator();
        buf_ += '"';
        buf_ += escapeJsonString(key);
        buf_ += "\":";
        buf_ += raw_value;
    }
    void str(std::string_view key, std::string_view value)
    {
        writeSeparator();
        buf_ += '"';
        buf_ += escapeJsonString(key);
        buf_ += "\":\"";
        buf_ += escapeJsonString(value);
        buf_ += '"';
    }
    void strOrNull(std::string_view key, const std::optional<std::string>& value)
    {
        if (value.has_value())
            str(key, *value);
        else
            rawKey(key, "null");
    }
    void integer(std::string_view key, std::size_t value)
    {
        rawKey(key, std::to_string(value));
    }
    void integerOrNull(std::string_view key, const std::optional<std::size_t>& value)
    {
        if (value.has_value())
            integer(key, *value);
        else
            rawKey(key, "null");
    }
    void number(std::string_view key, double value)
    {
        rawKey(key, formatDouble2(value));
    }
    void boolean(std::string_view key, bool value)
    {
        rawKey(key, value ? "true" : "false");
    }

    // No-op shim retained for callers that previously had to mark array slots;
    // now writeSeparator handles all separators automatically.
    void nextArrayElement() {}

    // Emit a bare string as an array element.
    void stringElement(std::string_view value)
    {
        writeSeparator();
        buf_ += '"';
        buf_ += escapeJsonString(value);
        buf_ += '"';
    }

private:
    void writeSeparator()
    {
        if (stack_.empty())
            return;
        auto& frame = stack_.back();
        if (frame.has_first)
            buf_ += ',';
        frame.has_first = true;
    }

    struct Frame
    {
        bool is_array;
        bool has_first;
    };
    std::string buf_;
    std::vector<Frame> stack_;
};

inline void writeSourceLocation(JsonWriter& w, std::string_view key, const SourceLocation& loc)
{
    w.beginObject(key);
    w.str("file", loc.file);
    w.integer("line", loc.line);
    w.integer("column", loc.column);
    w.endObject();
}

inline void writeFieldLayout(JsonWriter& w, const EmittedFieldLayout& f)
{
    w.nextArrayElement();
    w.beginObject();
    w.str("name", f.name);
    w.str("type", f.type);
    w.str("kind", f.kind);
    w.integer("size", f.size);
    w.integer("alignment", f.alignment);
    w.integer("offset", f.offset);
    w.integer("padding_before", f.padding_before);
    w.integer("original_index", f.original_index);
    w.integerOrNull("source_line", f.source_line);
    w.integerOrNull("source_end_line", f.source_end_line);
    w.endObject();
}

inline void writeLayoutObject(JsonWriter& w, std::string_view key, const EmittedLayout& layout)
{
    w.beginObject(key);
    w.integer("total_size", layout.total_size);
    w.integer("total_alignment", layout.total_alignment);
    w.integer("total_padding", layout.total_padding);
    w.integer("useful_data_size", layout.useful_data_size);
    w.number("padding_percentage", layout.padding_percentage);
    w.integer("trailing_padding", layout.trailing_padding);
    w.beginArray("fields");
    for (const auto& f : layout.fields)
        writeFieldLayout(w, f);
    w.endArray();
    w.endObject();
}

inline void writeDiagnostic(JsonWriter& w, const Diagnostic& d)
{
    w.nextArrayElement();
    w.beginObject();
    w.str("code", d.code);
    w.str("severity", severityString(d.severity));
    w.str("message", d.message);
    writeSourceLocation(w, "location", d.location);
    w.strOrNull("struct_name", d.struct_name);
    w.strOrNull("field_name", d.field_name);
    w.endObject();
}

} // namespace detail

inline std::string toJson(const AnalysisResult& r)
{
    detail::JsonWriter w;
    w.beginObject();
    w.str("schema_version", r.schema_version);

    w.beginObject("generator");
    w.str("name", r.generator.name);
    w.str("version", r.generator.version);
    w.str("variant", r.generator.variant);
    w.endObject();

    w.str("platform", r.platform);

    w.beginObject("input");
    w.str("file", r.input.file);
    w.str("analyzed_at", r.input.analyzed_at);
    w.endObject();

    w.beginArray("structs");
    for (const auto& s : r.structs)
    {
        w.nextArrayElement();
        w.beginObject();
        w.str("name", s.name);
        w.strOrNull("qualified_name", s.qualified_name);
        w.str("kind", s.kind);
        detail::writeSourceLocation(w, "source_location", s.source_location);
        detail::writeLayoutObject(w, "original", s.original);

        if (s.optimized.has_value())
            detail::writeLayoutObject(w, "optimized", *s.optimized);
        else
            w.rawKey("optimized", "null");

        w.integerOrNull("bytes_saved", s.bytes_saved);
        w.boolean("is_already_optimal", s.is_already_optimal);
        w.boolean("is_partial", s.is_partial);
        w.integerOrNull("source_end_line", s.source_end_line);

        if (s.suggested_order.has_value())
        {
            w.beginArray("suggested_order");
            for (const auto& name : *s.suggested_order)
                w.stringElement(name);
            w.endArray();
        }
        else
        {
            w.rawKey("suggested_order", "null");
        }
        w.endObject();
    }
    w.endArray();

    w.beginArray("warnings");
    for (const auto& d : r.warnings)
        detail::writeDiagnostic(w, d);
    w.endArray();

    w.beginArray("errors");
    for (const auto& d : r.errors)
        detail::writeDiagnostic(w, d);
    w.endArray();

    w.endObject();
    return w.take();
}

// ─── Text reporter — minimal, human-readable ─────────────────────────────────

inline std::string toText(const AnalysisResult& r)
{
    std::string out;
    out.reserve(1024);

    out += "struct-align analysis (";
    out += r.platform;
    out += ")\n";
    out += "  input: ";
    out += r.input.file;
    out += '\n';
    out += "  variant: ";
    out += r.generator.variant;
    out += "\n\n";

    for (const auto& s : r.structs)
    {
        out += "=== ";
        out += s.kind;
        out += ' ';
        out += s.name;
        out += " (";
        out += std::to_string(s.original.total_size);
        out += " bytes) ===\n";
        out += "  Alignment: ";
        out += std::to_string(s.original.total_alignment);
        out += "\n  Padding:   ";
        out += std::to_string(s.original.total_padding);
        out += " bytes (";
        out += detail::formatDouble2(s.original.padding_percentage);
        out += "%)\n";

        if (s.optimized.has_value() && !s.is_already_optimal && s.bytes_saved.has_value() &&
            *s.bytes_saved > 0)
        {
            out += "\n  ⚡ Suggested reorder saves ";
            out += std::to_string(*s.bytes_saved);
            out += " bytes (";
            out += std::to_string(s.original.total_size);
            out += " → ";
            out += std::to_string(s.optimized->total_size);
            out += "):\n";
            if (s.suggested_order.has_value())
            {
                for (const auto& name : *s.suggested_order)
                {
                    out += "    ";
                    out += name;
                    out += '\n';
                }
            }
        }
        else if (s.is_partial)
        {
            out += "  (incomplete: not every member could be sized — see warnings)\n";
        }
        else if (s.is_already_optimal)
        {
            out += "  (already optimal)\n";
        }
        out += '\n';
    }

    if (!r.warnings.empty())
    {
        out += "Warnings:\n";
        for (const auto& d : r.warnings)
        {
            out += "  [";
            out += d.code;
            out += "] ";
            out += d.message;
            out += '\n';
        }
    }
    if (!r.errors.empty())
    {
        out += "Errors:\n";
        for (const auto& d : r.errors)
        {
            out += "  [";
            out += d.code;
            out += "] ";
            out += d.message;
            out += '\n';
        }
    }

    return out;
}

} // namespace core
