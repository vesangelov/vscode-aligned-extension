#include <iostream>
#include "types.hpp"
#include <cassert>

int main() {

    auto info = getTypeInfo(PrimitiveType::DOUBLE, TargetPlatform::X86_64_LINUX);

    assert(info.size == 8);
    assert(info.alignment == 8);

    auto info2 = getTypeInfo(PrimitiveType::LONG_DOUBLE, TargetPlatform::X86_64_WINDOWS);
    assert(info2.size == 8);
    assert(info2.alignment == 8);

    return 0;
}