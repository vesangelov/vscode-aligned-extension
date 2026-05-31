#pragma once

#include "core/diagnostic.hpp"
#include "core/layout_engine.hpp"

#include <algorithm>
#include <cstddef>
#include <vector>

struct OptimizationResult
{
    StructLayout original;                   // layout in the original order
    StructLayout optimized;                  // layout in the optimal order
    std::vector<FieldInfo> optimized_fields; // fields in the new order
    std::size_t bytes_saved;                 // bytes saved
    bool is_already_optimal;                 // true if no improvement is possible

    // Errors-as-data (ADR-0007). For pure layout math both stay empty; parser
    // and resolver upstream populate them when the input has user-driven issues.
    std::vector<core::Diagnostic> warnings;
    std::vector<core::Diagnostic> errors;
};

inline OptimizationResult optimizeLayout(const std::string& struct_name,
                                         const std::vector<FieldInfo>& fields,
                                         [[maybe_unused]] TargetPlatform platform)
{
    OptimizationResult result;

    // 1. Compute the original layout.
    result.original = computeLayout(struct_name, fields);

    // 2. Make a copy of the fields for optimization.
    result.optimized_fields = fields;

    // 3. Sort by alignment desc, then size desc. Stable sort preserves the
    //    original order for equally-aligned/sized fields, which keeps the
    //    diff minimal and the suggested reorder predictable.
    //
    //    Pinned fields (vtable pointer, base-class subobject) must stay first
    //    in their original order — the C++ ABI puts them there and we can't
    //    move them. Pinned beats unpinned outright; pinned-vs-pinned falls
    //    back to original_index.
    std::stable_sort(result.optimized_fields.begin(),
                     result.optimized_fields.end(),
                     [](const FieldInfo& a, const FieldInfo& b)
                     {
                         if (a.is_pinned != b.is_pinned)
                             return a.is_pinned;
                         if (a.is_pinned)
                             return a.original_index < b.original_index;
                         if (a.type_info.alignment != b.type_info.alignment)
                             return a.type_info.alignment > b.type_info.alignment;
                         return a.type_info.size > b.type_info.size;
                     });

    // 4. Compute the optimized layout.
    result.optimized = computeLayout(struct_name, result.optimized_fields);

    // 5. Compute bytes saved.
    result.bytes_saved = result.original.total_size - result.optimized.total_size;

    // 6. Already optimal if no bytes saved.
    result.is_already_optimal = (result.bytes_saved == 0);

    return result;
}
