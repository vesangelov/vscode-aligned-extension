#pragma once

#include "core/portability.hpp"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

enum class PrimitiveType : std::uint8_t
{
    BOOL = 0,
    CHAR,
    UCHAR,
    SHORT,
    USHORT,
    INT,
    UINT,
    LONG,
    ULONG,
    LONGLONG,
    ULONGLONG,
    FLOAT,
    DOUBLE,
    LONG_DOUBLE,
    POINTER,
    INT8,
    UINT8,
    INT16,
    UINT16,
    INT32,
    UINT32,
    INT64,
    UINT64,
    SIZE_T,
    PTRDIFF_T,
    CUSTOM_TYPE
};

enum class TargetPlatform : std::uint8_t
{
    X86_64_LINUX = 0,
    X86_64_WINDOWS,
    X86_32
};

struct TypeInfo
{
    std::size_t size;
    std::size_t alignment;
};

struct FieldInfo
{
    std::string name;           // field name
    PrimitiveType type;         // field type tag
    TypeInfo type_info;         // size + alignment (may come from a custom resolver)
    std::size_t original_index; // position in the original declaration

    // Fields marked `is_pinned` keep their original-order position at the
    // front of the struct and are NOT moved by the optimizer. Used for:
    //   * the synthetic vtable pointer of polymorphic structs (ADR-0012),
    //   * base-class subobjects in single-inheritance models (v1.x).
    // Optimizer contract: all pinned fields appear before any unpinned field
    // in the input order; this matches how C++ ABIs lay them out.
    bool is_pinned = false;

    // Flexible array member (`T data[]`): must remain the last member.
    bool is_pinned_last = false;
};

constexpr std::string_view toString(PrimitiveType type)
{
    switch (type)
    {
    case PrimitiveType::BOOL:
        return "bool";
    case PrimitiveType::CHAR:
        return "char";
    case PrimitiveType::UCHAR:
        return "unsigned char";
    case PrimitiveType::SHORT:
        return "short";
    case PrimitiveType::USHORT:
        return "unsigned short";
    case PrimitiveType::INT:
        return "int";
    case PrimitiveType::UINT:
        return "unsigned int";
    case PrimitiveType::LONG:
        return "long";
    case PrimitiveType::ULONG:
        return "unsigned long";
    case PrimitiveType::LONGLONG:
        return "long long";
    case PrimitiveType::ULONGLONG:
        return "unsigned long long";
    case PrimitiveType::FLOAT:
        return "float";
    case PrimitiveType::DOUBLE:
        return "double";
    case PrimitiveType::LONG_DOUBLE:
        return "long double";
    case PrimitiveType::POINTER:
        return "void*";
    case PrimitiveType::INT8:
        return "int8_t";
    case PrimitiveType::UINT8:
        return "uint8_t";
    case PrimitiveType::INT16:
        return "int16_t";
    case PrimitiveType::UINT16:
        return "uint16_t";
    case PrimitiveType::INT32:
        return "int32_t";
    case PrimitiveType::UINT32:
        return "uint32_t";
    case PrimitiveType::INT64:
        return "int64_t";
    case PrimitiveType::UINT64:
        return "uint64_t";
    case PrimitiveType::SIZE_T:
        return "size_t";
    case PrimitiveType::PTRDIFF_T:
        return "ptrdiff_t";
    case PrimitiveType::CUSTOM_TYPE:
        return "custom";
    }
    assert(false && "unreachable: PrimitiveType enumeration exhausted");
    STRUCT_ALIGN_UNREACHABLE();
}

constexpr std::string_view toString(TargetPlatform platform)
{
    switch (platform)
    {
    case TargetPlatform::X86_64_LINUX:
        return "x86_64-linux";
    case TargetPlatform::X86_64_WINDOWS:
        return "x86_64-windows";
    case TargetPlatform::X86_32:
        return "x86_32";
    }
    assert(false && "unreachable: TargetPlatform enumeration exhausted");
    STRUCT_ALIGN_UNREACHABLE();
}

// Precondition: `type` is one of the primitive enumerators (NOT CUSTOM_TYPE).
// CUSTOM_TYPE has no intrinsic size; the caller must use the TypeResolver
// (see ADR-0005) for non-primitive types. Calling this with CUSTOM_TYPE is
// a programmer bug, not user input — see ADR-0007.
constexpr TypeInfo getTypeInfo(PrimitiveType type, TargetPlatform platform)
{
    assert(type != PrimitiveType::CUSTOM_TYPE &&
           "getTypeInfo precondition violated: CUSTOM_TYPE has no intrinsic size");

    TypeInfo info{ 0, 0 };
    switch (type)
    {
    case PrimitiveType::BOOL:
    case PrimitiveType::CHAR:
    case PrimitiveType::UCHAR:
        info.size = 1;
        info.alignment = 1;
        break;
    case PrimitiveType::SHORT:
    case PrimitiveType::USHORT:
        info.size = 2;
        info.alignment = 2;
        break;
    case PrimitiveType::INT:
    case PrimitiveType::UINT:
    case PrimitiveType::FLOAT:
        info.size = 4;
        info.alignment = 4;
        break;
    case PrimitiveType::LONG:
    case PrimitiveType::ULONG:
        if (platform == TargetPlatform::X86_64_LINUX)
        {
            info.size = 8;
            info.alignment = 8;
        }
        else
        {
            info.size = 4;
            info.alignment = 4;
        }
        break;
    case PrimitiveType::LONGLONG:
    case PrimitiveType::ULONGLONG:
    case PrimitiveType::DOUBLE:
        info.size = 8;
        // The i386 System V ABI aligns 8-byte scalars to 4 inside structs.
        info.alignment = (platform == TargetPlatform::X86_32) ? 4 : 8;
        break;
    case PrimitiveType::LONG_DOUBLE:
        if (platform == TargetPlatform::X86_64_WINDOWS)
        {
            info.size = 8;
            info.alignment = 8;
        }
        else if (platform == TargetPlatform::X86_32)
        {
            info.size = 12;
            info.alignment = 4;
        }
        else
        {
            info.size = 16;
            info.alignment = 16;
        }
        break;
    case PrimitiveType::INT8:
    case PrimitiveType::UINT8:
        info.size = 1;
        info.alignment = 1;
        break;
    case PrimitiveType::INT16:
    case PrimitiveType::UINT16:
        info.size = 2;
        info.alignment = 2;
        break;
    case PrimitiveType::INT32:
    case PrimitiveType::UINT32:
        info.size = 4;
        info.alignment = 4;
        break;
    case PrimitiveType::INT64:
    case PrimitiveType::UINT64:
        info.size = 8;
        info.alignment = (platform == TargetPlatform::X86_32) ? 4 : 8;
        break;
    case PrimitiveType::POINTER:
    case PrimitiveType::SIZE_T:
    case PrimitiveType::PTRDIFF_T:
        if (platform == TargetPlatform::X86_32)
        {
            info.size = 4;
            info.alignment = 4;
        }
        else
        {
            info.size = 8;
            info.alignment = 8;
        }
        break;
    case PrimitiveType::CUSTOM_TYPE:
        // Unreachable per the precondition above.
        assert(false && "CUSTOM_TYPE is forbidden by precondition");
        STRUCT_ALIGN_UNREACHABLE();
    }

    return info;
}
