#ifndef LAYOUT_ENGINE_HPP
#define LAYOUT_ENGINE_HPP

#include <string>
#include <vector>
#include <algorithm>
#include <numeric>
#include "types.hpp"

struct FieldLayout 
{
    std::string name;             // име на полето
    PrimitiveType type;           // тип
    std::size_t size;             // sizeof на полето
    std::size_t alignment;        // alignof на полето
    std::size_t offset;           // offset от началото на struct-а
    std::size_t padding_before;   // padding вмъкнат ПРЕДИ това поле
    std::size_t original_index;   // оригинална позиция в декларацията
};

struct StructLayout 
{
    std::string struct_name;                // име на struct-а
    std::vector<FieldLayout> fields;        // layout на всяко поле
    std::size_t total_size;                 // sizeof на целия struct
    std::size_t total_alignment;            // alignof на целия struct
    std::size_t total_padding;              // общо padding (вкл. trailing)
    std::size_t trailing_padding;           // padding след последното поле
    std::size_t useful_data_size;           // сума от sizeof на всички полета (без padding)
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

        // Изчисли padding нужен за подравняване
        std::size_t remainder = offset % align;
        std::size_t padding = (remainder == 0) ? 0 : (align - remainder);

        FieldLayout fl;
        fl.name           = field.name;
        fl.type           = field.type;
        fl.size           = field.type_info.size;
        fl.alignment      = align;
        fl.offset         = offset + padding;
        fl.padding_before = padding;
        fl.original_index = field.original_index;

        totalPadding  += padding;
        usefulDataSize += field.type_info.size;
        offset = fl.offset + fl.size;

        layout.fields.push_back(fl);
    }

    // Trailing padding — struct размерът трябва да е кратен на maxAlignment
    std::size_t remainder    = offset % maxAlignment;
    std::size_t trailingPadding = (remainder == 0) ? 0 : (maxAlignment - remainder);
    std::size_t totalSize    = offset + trailingPadding;

    totalPadding += trailingPadding;

    layout.total_size      = totalSize;
    layout.total_alignment = maxAlignment;
    layout.total_padding   = totalPadding;
    layout.trailing_padding = trailingPadding;
    layout.useful_data_size = usefulDataSize;

    return layout;
}

#endif // LAYOUT_ENGINE_HPP