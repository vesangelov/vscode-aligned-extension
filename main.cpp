#include <iostream>
#include "types.hpp"
#include "layout_engine.hpp"
#include <cassert>

struct BadOrder 
{
    char a;      // 1 byte
    double b;    // 8 bytes
    int c;       // 4 bytes
    char d;      // 1 byte
};

struct GoodOrder 
{
    double b;    // 8 bytes
    int c;       // 4 bytes
    char a;      // 1 byte
    char d;      // 1 byte
};

int main() {

    BadOrder badStruct;

    std::vector<FieldInfo> badFields = {
        {"a", PrimitiveType::CHAR,   getTypeInfo(PrimitiveType::CHAR,   TargetPlatform::X86_64_WINDOWS), 0},
        {"b", PrimitiveType::DOUBLE, getTypeInfo(PrimitiveType::DOUBLE, TargetPlatform::X86_64_WINDOWS), 1},
        {"c", PrimitiveType::INT,    getTypeInfo(PrimitiveType::INT,    TargetPlatform::X86_64_WINDOWS), 2},
        {"d", PrimitiveType::CHAR,   getTypeInfo(PrimitiveType::CHAR,   TargetPlatform::X86_64_WINDOWS), 3}
    };

    auto badLayout = computeLayout("BadOrder", badFields);

    static_assert(sizeof(BadOrder) == 24, "Unexpected size for BadOrder");
    assert(badLayout.total_size == 24);
    assert(badLayout.total_alignment == 8);
    assert(badLayout.total_padding == 10); // 7 bytes before 'b' + 3 trailing
    assert(badLayout.trailing_padding == 3);
    assert(badLayout.useful_data_size == 14); // 1 + 8 + 4 + 1

    GoodOrder goodStruct;
    std::vector<FieldInfo> goodFields = {
        {"b", PrimitiveType::DOUBLE, getTypeInfo(PrimitiveType::DOUBLE, TargetPlatform::X86_64_WINDOWS), 0},
        {"c", PrimitiveType::INT,    getTypeInfo(PrimitiveType::INT,    TargetPlatform::X86_64_WINDOWS), 1},
        {"a", PrimitiveType::CHAR,   getTypeInfo(PrimitiveType::CHAR,   TargetPlatform::X86_64_WINDOWS), 2},
        {"d", PrimitiveType::CHAR,   getTypeInfo(PrimitiveType::CHAR,   TargetPlatform::X86_64_WINDOWS), 3}
    };

    static_assert(sizeof(GoodOrder) == 16, "Unexpected size for GoodOrder");

    return 0;
}