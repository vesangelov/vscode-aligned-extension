#ifndef TYPES_HPP
#define TYPES_HPP

#include <cstdint>
#include <string>
#include <string_view>
#include <cassert>
#include <stdexcept>

enum class PrimitiveType : uint8_t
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

enum class TargetPlatform : uint8_t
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
    std::string name;           // име на полето
    PrimitiveType type;         // тип
    TypeInfo type_info;         // size + alignment (може да е custom)
    std::size_t original_index; // позиция в оригиналната декларация
};


constexpr std::string_view toString(PrimitiveType type)
{
    switch (type)
    {
        case PrimitiveType::BOOL:        return "bool";
        case PrimitiveType::CHAR:        return "char";
        case PrimitiveType::UCHAR:       return "unsigned char";
        case PrimitiveType::SHORT:       return "short";
        case PrimitiveType::USHORT:      return "unsigned short";
        case PrimitiveType::INT:         return "int";
        case PrimitiveType::UINT:        return "unsigned int";
        case PrimitiveType::LONG:        return "long";
        case PrimitiveType::ULONG:       return "unsigned long";
        case PrimitiveType::LONGLONG:    return "long long";
        case PrimitiveType::ULONGLONG:   return "unsigned long long";
        case PrimitiveType::FLOAT:       return "float";
        case PrimitiveType::DOUBLE:      return "double";
        case PrimitiveType::LONG_DOUBLE: return "long double";
        case PrimitiveType::POINTER:     return "void*";
        case PrimitiveType::INT8:        return "int8_t";
        case PrimitiveType::UINT8:       return "uint8_t";
        case PrimitiveType::INT16:       return "int16_t";
        case PrimitiveType::UINT16:      return "uint16_t";
        case PrimitiveType::INT32:       return "int32_t";
        case PrimitiveType::UINT32:      return "uint32_t";
        case PrimitiveType::INT64:       return "int64_t";
        case PrimitiveType::UINT64:      return "uint64_t";
        case PrimitiveType::SIZE_T:      return "size_t";
        case PrimitiveType::PTRDIFF_T:   return "ptrdiff_t";
        case PrimitiveType::CUSTOM_TYPE: return "custom";
        default:                         return "<unknown>";
    }
}

constexpr std::string_view toString(TargetPlatform platform)
{
    switch (platform)
    {
        case TargetPlatform::X86_64_LINUX:   return "x86_64-linux";
        case TargetPlatform::X86_64_WINDOWS: return "x86_64-windows";
        case TargetPlatform::X86_32:         return "x86_32";
        default:                             return "<unknown>";
    }
}

constexpr TypeInfo getTypeInfo(PrimitiveType type, TargetPlatform platform)
{
    TypeInfo info;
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
            if(platform == TargetPlatform::X86_64_LINUX)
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
            info.alignment = 8;
            break;
        case PrimitiveType::LONG_DOUBLE:
            if (platform == TargetPlatform::X86_64_WINDOWS)
            {
                info.size = 8;
                info.alignment = 8;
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
            info.alignment = 8;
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
        default:
            throw std::invalid_argument("Unknown Primitive type!");
            break;
    }

    return info;
}

#endif // TYPES_HPP
