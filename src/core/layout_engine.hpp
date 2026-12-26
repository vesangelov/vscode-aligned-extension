#pragma once

#include "core/types.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

struct FieldLayout
{
    std::string name;           // field name
    PrimitiveType type;         // field type
    std::size_t size;           // sizeof of the field
    std::size_t alignment;      // alignof of the field
    std::size_t offset;         // offset from the start of the struct
    std::size_t padding_before; // padding inserted BEFORE this field
    std::size_t original_index; // original position in the declaration
};

struct StructLayout
{
    std::string struct_name;         // struct name
    std::vector<FieldLayout> fields; // layout of every field
    std::size_t total_size;          // sizeof of the entire struct
    std::size_t total_alignment;     // alignof of the entire struct
    std::size_t total_padding;       // total padding (incl. trailing)
    std::size_t trailing_padding;    // padding after the last field
    std::size_t useful_data_size;    // sum of sizeof of all fields (no padding)
};

// `min_align` is the alignment requested on the type itself (`struct alignas(64) S`).
inline StructLayout computeLayout(const std::string& struct_name,
                                  const std::vector<FieldInfo>& fields,
                                  std::size_t min_align = 1)
{
    StructLayout layout;
    layout.struct_name = struct_name;
    std::size_t offset = 0;
    std::size_t maxAlignment = std::max<std::size_t>(min_align, 1);
    std::size_t totalPadding = 0;
    std::size_t usefulDataSize = 0;

    for (std::size_t i = 0; i < fields.size(); ++i)
    {
        const auto& field = fields[i];
        std::size_t align = field.type_info.alignment;
        maxAlignment = std::max(maxAlignment, align);

        // Padding required to align the next field.
        std::size_t remainder = offset % align;
        std::size_t padding = (remainder == 0) ? 0 : (align - remainder);

        FieldLayout fl;
        fl.name = field.name;
        fl.type = field.type;
        fl.size = field.type_info.size;
        fl.alignment = align;
        fl.offset = offset + padding;
        fl.padding_before = padding;
        fl.original_index = field.original_index;

        totalPadding += padding;
        usefulDataSize += field.type_info.size;
        offset = fl.offset + fl.size;

        layout.fields.push_back(fl);
    }

    // Trailing padding — total struct size must be a multiple of maxAlignment.
    std::size_t remainder = offset % maxAlignment;
    std::size_t trailingPadding = (remainder == 0) ? 0 : (maxAlignment - remainder);
    std::size_t totalSize = offset + trailingPadding;

    totalPadding += trailingPadding;

    layout.total_size = totalSize;
    layout.total_alignment = maxAlignment;
    layout.total_padding = totalPadding;
    layout.trailing_padding = trailingPadding;
    layout.useful_data_size = usefulDataSize;

    return layout;
}

// ─── Bitfield layout ──────────────────────────────────────────────────────────
//
// Input entry — one per field in declaration order (regular OR bitfield).
struct BitfieldEntry
{
    bool is_bitfield = false;

    // When is_bitfield:
    std::size_t bf_width = 0;   // bit count N in T : N
    std::size_t unit_size = 0;  // sizeof(T) in bytes
    std::size_t unit_align = 0; // alignof(T) in bytes
    bool is_unnamed = false;

    // When !is_bitfield:
    std::string name;
    PrimitiveType type = PrimitiveType::INT;
    std::size_t field_size = 0;  // sizeof in bytes
    std::size_t field_align = 0; // alignof in bytes
    std::size_t original_index = 0;
};

// Computes the layout of a struct that contains bitfields.
//
// System V / Itanium (GCC, Clang):
//   * A bitfield goes at the next free bit unless it would straddle a boundary
//     of its declared type; then it moves to the next such boundary.
//   * The storage is shared with neighbouring fields: `char c; int f : 3;`
//     fits in 4 bytes.
//   * Unnamed bitfields do not raise the struct's alignment; `T : 0` skips to
//     the next T boundary.
//
// Microsoft (`msvc`):
//   * Adjacent bitfields share a unit only when their types have equal size,
//     and a unit always occupies sizeof(T) bytes.
//
// `fields` in the result holds the regular members only; padding counts whole
// unused bytes, not spare bits inside a storage unit.
inline StructLayout computeBitfieldLayout(const std::string& struct_name,
                                          const std::vector<BitfieldEntry>& entries,
                                          bool msvc = false,
                                          std::size_t pack_n = 0,
                                          std::size_t min_align = 1)
{
    const auto alignup = [](std::size_t v, std::size_t a) -> std::size_t
    { return a <= 1 ? v : (v + a - 1) / a * a; };
    const auto cap = [&](std::size_t a) { return pack_n > 0 ? std::min(a, pack_n) : a; };

    StructLayout layout;
    layout.struct_name = struct_name;

    std::size_t max_align = 1;
    std::size_t bit = 0; // next free bit
    std::size_t padding = 0;

    std::size_t unit_size = 0; // open MSVC storage unit, 0 = none
    std::size_t unit_used = 0;

    for (const auto& e : entries)
    {
        if (!e.is_bitfield)
        {
            unit_size = 0;
            const std::size_t end = (bit + 7) / 8;
            FieldLayout fl;
            fl.name = e.name;
            fl.type = e.type;
            fl.size = e.field_size;
            fl.alignment = cap(e.field_align);
            fl.offset = alignup(end, fl.alignment);
            fl.padding_before = fl.offset - end;
            fl.original_index = e.original_index;
            padding += fl.padding_before;
            max_align = std::max(max_align, fl.alignment);
            bit = (fl.offset + fl.size) * 8;
            layout.fields.push_back(fl);
            continue;
        }

        const std::size_t unit_bits = e.unit_size * 8;
        if (msvc)
        {
            if (e.bf_width == 0)
            {
                // Only meaningful right after another bitfield.
                if (unit_size > 0)
                {
                    const std::size_t end = bit / 8;
                    bit = alignup(end, cap(e.unit_align)) * 8;
                    padding += bit / 8 - end;
                    max_align = std::max(max_align, cap(e.unit_align));
                }
                unit_size = 0;
                continue;
            }
            if (unit_size != e.unit_size || unit_used + e.bf_width > unit_bits)
            {
                const std::size_t start = alignup(bit / 8, cap(e.unit_align));
                padding += start - bit / 8;
                bit = (start + e.unit_size) * 8;
                unit_size = e.unit_size;
                unit_used = 0;
            }
            unit_used += e.bf_width;
            max_align = std::max(max_align, cap(e.unit_align));
            continue;
        }

        // The boundary is the type's alignment, which on i386 is smaller than
        // its size for 64-bit types.
        const std::size_t before = (bit + 7) / 8;
        const std::size_t align_bits = std::max<std::size_t>(e.unit_align, 1) * 8;
        const bool straddles =
            pack_n == 0 && alignup(bit % align_bits + e.bf_width, align_bits) > unit_bits;
        if (e.bf_width == 0 || straddles)
            bit = alignup(bit, align_bits);
        if (bit / 8 > before)
            padding += bit / 8 - before;
        bit += e.bf_width;
        if (!e.is_unnamed)
            max_align = std::max(max_align, cap(e.unit_align));
    }

    max_align = std::max(max_align, min_align);
    const std::size_t byte_end = (bit + 7) / 8;
    layout.total_size = alignup(byte_end, max_align);
    layout.total_alignment = max_align;
    layout.trailing_padding = layout.total_size - byte_end;
    layout.total_padding = padding + layout.trailing_padding;
    layout.useful_data_size = layout.total_size - layout.total_padding;
    return layout;
}

// Packed layout: same algorithm as computeLayout but each field's effective
// alignment is capped to min(field_align, pack_n). The struct's overall
// alignment is also capped. Used for #pragma pack(N) and __attribute__((packed))
// which both map to a pack_n value (1 for fully packed). ADR-0012 v1.x.
inline StructLayout computePackedLayout(const std::string& struct_name,
                                        const std::vector<FieldInfo>& fields,
                                        std::size_t pack_n,
                                        std::size_t min_align = 1)
{
    if (pack_n == 0)
        pack_n = 1; // safety: treat 0 as pack(1)

    StructLayout layout;
    layout.struct_name = struct_name;
    std::size_t offset = 0;
    std::size_t maxNaturalAlignment = 1;
    std::size_t totalPadding = 0;
    std::size_t usefulDataSize = 0;

    for (std::size_t i = 0; i < fields.size(); ++i)
    {
        const auto& field = fields[i];
        const std::size_t natural_align = field.type_info.alignment;
        const std::size_t effective_align = std::min(natural_align, pack_n);
        maxNaturalAlignment = std::max(maxNaturalAlignment, natural_align);

        const std::size_t remainder = (effective_align > 0) ? (offset % effective_align) : 0;
        const std::size_t padding = (remainder == 0) ? 0 : (effective_align - remainder);

        FieldLayout fl;
        fl.name = field.name;
        fl.type = field.type;
        fl.size = field.type_info.size;
        fl.alignment = effective_align;
        fl.offset = offset + padding;
        fl.padding_before = padding;
        fl.original_index = field.original_index;

        totalPadding += padding;
        usefulDataSize += field.type_info.size;
        offset = fl.offset + fl.size;

        layout.fields.push_back(fl);
    }

    // Trailing padding rounds struct size up to its effective alignment
    // (which is also capped by pack_n).
    const std::size_t struct_align = std::max(std::min(maxNaturalAlignment, pack_n), min_align);
    const std::size_t remainder = (struct_align > 0) ? (offset % struct_align) : 0;
    const std::size_t trailingPadding = (remainder == 0) ? 0 : (struct_align - remainder);
    const std::size_t totalSize = offset + trailingPadding;

    totalPadding += trailingPadding;

    layout.total_size = totalSize;
    layout.total_alignment = struct_align;
    layout.total_padding = totalPadding;
    layout.trailing_padding = trailingPadding;
    layout.useful_data_size = usefulDataSize;
    return layout;
}

// Union layout: all members share offset 0, total_size = max(member_size)
// rounded up to max(member_align). No inter-member padding; only trailing
// padding is possible (to satisfy alignment). Never optimized (ADR-0012).
inline StructLayout computeUnionLayout(const std::string& struct_name,
                                       const std::vector<FieldInfo>& fields,
                                       std::size_t pack_n = 0,
                                       std::size_t min_align = 1)
{
    StructLayout layout;
    layout.struct_name = struct_name;
    std::size_t maxAlignment = std::max<std::size_t>(min_align, 1);
    std::size_t maxFieldSize = 0;

    for (std::size_t i = 0; i < fields.size(); ++i)
    {
        const auto& field = fields[i];
        const std::size_t align =
            pack_n > 0 ? std::min(field.type_info.alignment, pack_n) : field.type_info.alignment;
        const std::size_t size = field.type_info.size;
        maxAlignment = std::max(maxAlignment, align);
        maxFieldSize = std::max(maxFieldSize, size);

        FieldLayout fl;
        fl.name = field.name;
        fl.type = field.type;
        fl.size = size;
        fl.alignment = align;
        fl.offset = 0;
        fl.padding_before = 0;
        fl.original_index = field.original_index;
        layout.fields.push_back(fl);
    }

    const std::size_t remainder = maxFieldSize % maxAlignment;
    const std::size_t trailingPadding = (remainder == 0) ? 0 : (maxAlignment - remainder);
    const std::size_t totalSize = maxFieldSize + trailingPadding;

    layout.total_size = totalSize;
    layout.total_alignment = maxAlignment;
    layout.trailing_padding = trailingPadding;
    layout.useful_data_size = maxFieldSize;
    layout.total_padding = trailingPadding;
    return layout;
}
