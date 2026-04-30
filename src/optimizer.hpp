#ifndef OPTIMIZER_HPP
#define OPTIMIZER_HPP

#include "layout_engine.hpp"
#include <vector>
#include <algorithm>
#include <cstdint>

struct OptimizationResult 
{
    StructLayout original;          // layout с оригиналната подредба
    StructLayout optimized;         // layout с оптималната подредба
    std::vector<FieldInfo> optimized_fields; // полетата в нов ред
    std::size_t bytes_saved;        // спестени байтове
    bool is_already_optimal;        // true ако няма какво да се подобри
};

inline OptimizationResult optimizeLayout(const std::string& struct_name,
                                  const std::vector<FieldInfo>& fields,
                                  [[maybe_unused]] TargetPlatform platform)
{
    OptimizationResult result;

    // 1. Изчисляваме оригиналния layout
    result.original = computeLayout(struct_name, fields);

    // 2. Създаваме копие на полетата за оптимизация
    result.optimized_fields = fields;

    // 3. Сортираме полетата по alignment и size
    std::stable_sort(result.optimized_fields.begin(), result.optimized_fields.end(),
        [](const FieldInfo& a, const FieldInfo& b) {
            if (a.type_info.alignment != b.type_info.alignment)
                return a.type_info.alignment > b.type_info.alignment;
            return a.type_info.size > b.type_info.size;
        });

    // 4. Изчисляваме оптималния layout
    result.optimized = computeLayout(struct_name, result.optimized_fields);

    // 5. Изчисляваме спестените байтове
    result.bytes_saved = result.original.total_size - result.optimized.total_size;

    // 6. Проверяваме дали вече е оптимално
    result.is_already_optimal = (result.bytes_saved == 0);

    return result;

}

#endif // OPTIMIZER_HPP