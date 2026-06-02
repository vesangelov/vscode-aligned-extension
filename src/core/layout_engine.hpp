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

inline StructLayout computeLayout(const std::string& struct_name,
                                  const std::vector<FieldInfo>& fields)
{
    StructLayout layout;
    layout.struct_name = struct_name;
    std::size_t offset = 0;
    std::size_t maxAlignment = 1;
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
    std::size_t bf_width = 0;    // bit count N in T : N
    std::size_t unit_size = 0;   // sizeof(T) in bytes
    std::size_t unit_align = 0;  // alignof(T) in bytes

    // When !is_bitfield:
    std::string name;
    PrimitiveType type = PrimitiveType::INT;
    std::size_t field_size = 0;   // sizeof in bytes
    std::size_t field_align = 0;  // alignof in bytes
    std::size_t original_index = 0;
};

// Computes struct total_size and total_alignment for a struct that contains
// bitfields, using the System V AMD64 / GCC-Clang packing rules:
//   * Consecutive same-type bitfields share a storage unit.
//   * A new storage unit starts when the type changes or the bits don't fit.
//   * Regular fields close any open bitfield unit and are placed normally.
//   * No sharing between regular fields and bitfield storage units (SysV rule).
//
// Returns a StructLayout where:
//   * total_size / total_alignment are authoritative.
//   * fields contains only the regular (non-bitfield) fields with correct offsets.
//   * useful_data_size / total_padding / trailing_padding are set to 0 because
//     bitfield-level padding is not broken down at this stage.
inline StructLayout computeBitfieldLayout(const std::string& struct_name,
                                          const std::vector<BitfieldEntry>& entries)
{
    auto alignup = [](std::size_t v, std::size_t a) -> std::size_t
    {
        if (a == 0)
            return v;
        const std::size_t r = v % a;
        return (r == 0) ? v : v + (a - r);
    };

    StructLayout layout;
    layout.struct_name = struct_name;

    std::size_t max_align = 1;
    std::size_t bit_offset = 0; // current bit position (always byte-aligned after regular fields)

    // Active bitfield unit state (bf_unit_size == 0 means no active unit)
    std::size_t bf_unit_start = 0; // byte offset where unit starts
    std::size_t bf_unit_size = 0;  // sizeof(T) bytes
    std::size_t bf_unit_bits = 0;  // bits consumed in this unit

    for (const auto& e : entries)
    {
        if (e.is_bitfield)
        {
            // Extend current unit when same type and bits fit.
            if (bf_unit_size == e.unit_size && bf_unit_bits + e.bf_width <= bf_unit_size * 8)
            {
                bf_unit_bits += e.bf_width;
                max_align = std::max(max_align, e.unit_align);
                continue;
            }

            // Close current unit and start a new one.
            if (bf_unit_size > 0)
                bit_offset = (bf_unit_start + bf_unit_size) * 8;
            else
                bit_offset = (bit_offset + 7) & ~std::size_t{ 7 }; // ceil to byte

            const std::size_t byte_pos = alignup(bit_offset / 8, e.unit_align);
            bf_unit_start = byte_pos;
            bf_unit_size = e.unit_size;
            bf_unit_bits = e.bf_width;
            bit_offset = byte_pos * 8;
            max_align = std::max(max_align, e.unit_align);
        }
        else
        {
            // Close any open bitfield unit.
            if (bf_unit_size > 0)
            {
                bit_offset = (bf_unit_start + bf_unit_size) * 8;
                bf_unit_size = 0;
                bf_unit_bits = 0;
            }

            const std::size_t byte_pos =
                alignup((bit_offset + 7) / 8, e.field_align);

            FieldLayout fl;
            fl.name = e.name;
            fl.type = e.type;
            fl.size = e.field_size;
            fl.alignment = e.field_align;
            fl.offset = byte_pos;
            fl.padding_before = 0; // bitfields between fields make this meaningless
            fl.original_index = e.original_index;
            layout.fields.push_back(fl);

            bit_offset = (byte_pos + e.field_size) * 8;
            max_align = std::max(max_align, e.field_align);
        }
    }

    // Close final bitfield unit.
    const std::size_t byte_end = (bf_unit_size > 0)
        ? (bf_unit_start + bf_unit_size)
        : ((bit_offset + 7) / 8);

    layout.total_size = alignup(byte_end, max_align);
    layout.total_alignment = max_align;
    layout.useful_data_size = 0; // bitfield breakdown not computed at this level
    layout.total_padding = 0;
    layout.trailing_padding = 0;
    return layout;
}

// Packed layout: same algorithm as computeLayout but each field's effective
// alignment is capped to min(field_align, pack_n). The struct's overall
// alignment is also capped. Used for #pragma pack(N) and __attribute__((packed))
// which both map to a pack_n value (1 for fully packed). ADR-0012 v1.x.
inline StructLayout computePackedLayout(const std::string& struct_name,
                                        const std::vector<FieldInfo>& fields,
                                        std::size_t pack_n)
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
    const std::size_t struct_align = std::min(maxNaturalAlignment, pack_n);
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
                                       const std::vector<FieldInfo>& fields)
{
    StructLayout layout;
    layout.struct_name = struct_name;
    std::size_t maxAlignment = 1;
    std::size_t maxFieldSize = 0;

    for (std::size_t i = 0; i < fields.size(); ++i)
    {
        const auto& field = fields[i];
        const std::size_t align = field.type_info.alignment;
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
