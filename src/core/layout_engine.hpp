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
