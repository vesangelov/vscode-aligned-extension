#pragma once

#include "core/diagnostic.hpp"
#include "core/layout_engine.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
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

namespace detail
{

// Builds an order by always taking the largest-aligned field that fits at the
// current offset without padding. Beats the plain sort when something pinned
// (a 4-byte base, say) leaves a gap at the front, or when a field's size is not
// a multiple of its alignment (alignas).
inline std::vector<FieldInfo> gapFillingOrder(const std::vector<FieldInfo>& sorted)
{
    std::vector<FieldInfo> out;
    out.reserve(sorted.size());
    std::vector<bool> used(sorted.size(), false);
    std::size_t offset = 0;
    while (out.size() < sorted.size())
    {
        std::size_t best = sorted.size();
        std::size_t best_pad = 0;
        for (std::size_t i = 0; i < sorted.size(); ++i)
        {
            if (used[i])
                continue;
            const std::size_t a = std::max<std::size_t>(sorted[i].type_info.alignment, 1);
            const std::size_t pad = (a - offset % a) % a;
            if (sorted[i].is_pinned)
            {
                best = i; // pinned fields lead, in order
                best_pad = pad;
                break;
            }
            if (sorted[i].is_pinned_last && best != sorted.size())
                continue;
            if (best == sorted.size() || pad < best_pad)
            {
                best = i;
                best_pad = pad;
            }
        }
        used[best] = true;
        offset += best_pad + sorted[best].type_info.size;
        out.push_back(sorted[best]);
    }
    return out;
}

} // namespace detail

inline OptimizationResult optimizeLayout(const std::string& struct_name,
                                         const std::vector<FieldInfo>& fields,
                                         [[maybe_unused]] TargetPlatform platform,
                                         std::size_t min_align = 1)
{
    OptimizationResult result;

    // 1. Compute the original layout.
    result.original = computeLayout(struct_name, fields, min_align);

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
                         if (a.is_pinned_last != b.is_pinned_last)
                             return b.is_pinned_last;
                         if (a.type_info.alignment != b.type_info.alignment)
                             return a.type_info.alignment > b.type_info.alignment;
                         return a.type_info.size > b.type_info.size;
                     });

    // 4. Compute the optimized layout.
    result.optimized = computeLayout(struct_name, result.optimized_fields, min_align);

    auto filled = detail::gapFillingOrder(result.optimized_fields);
    auto filled_layout = computeLayout(struct_name, filled, min_align);
    if (filled_layout.total_size < result.optimized.total_size)
    {
        result.optimized_fields = std::move(filled);
        result.optimized = std::move(filled_layout);
    }

    // Never propose something worse than what the user already has.
    if (result.optimized.total_size > result.original.total_size)
    {
        result.optimized_fields = fields;
        result.optimized = result.original;
    }

    // 5. Compute bytes saved.
    result.bytes_saved = result.original.total_size - result.optimized.total_size;

    // 6. Already optimal if no bytes saved.
    result.is_already_optimal = (result.bytes_saved == 0);

    return result;
}
