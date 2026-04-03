# Phase 1, Task 1: TypeInfo & FieldInfo

## Цел
Създай основните типове, които описват C++ типове и полета на struct.

## Файл: src/core/types.hpp

### 1. Enum `class PrimitiveType`
Изброй основните C++ примитивни типове:
- Bool, Char, UChar, Short, UShort
- Int, UInt, Long, ULong
- LongLong, ULongLong
- Float, Double, LongDouble
- Pointer (указател — размерът зависи от платформата)
- Int8, UInt8, Int16, UInt16, Int32, UInt32, Int64, UInt64
- SizeT, PtrDiffT
- Custom (за потребителски типове, където size/align се задават ръчно)

### 2. Enum `class TargetPlatform`
- x86_64_linux
- x86_64_windows
- x86_32
(Различните платформи имат различни размери за long, pointer, long double)

### 3. Struct `TypeInfo`
```cpp
struct TypeInfo {
    std::size_t size;       // sizeof(type)
    std::size_t alignment;  // alignof(type)
};
```

### 4. Функция `get_type_info`
```cpp
TypeInfo get_type_info(PrimitiveType type, TargetPlatform platform);
```
Връща размер и alignment за дадения тип на дадена платформа.

Подсказки за стойности (x86_64 Linux):
| Type        | size | align |
|-------------|------|-------|
| bool/char   |  1   |  1    |
| short       |  2   |  2    |
| int/float   |  4   |  4    |
| long        |  8   |  8    | (на Windows long e 4!)
| long long   |  8   |  8    |
| double      |  8   |  8    |
| long double | 16   | 16    | (на Windows e 8!)
| pointer     |  8   |  8    | (на x86_32 e 4!)
| size_t      |  8   |  8    | (на x86_32 e 4!)

### 5. Struct `FieldInfo`
```cpp
struct FieldInfo {
    std::string name;           // име на полето
    PrimitiveType type;         // тип
    TypeInfo type_info;         // size + alignment (може да е custom)
    std::size_t original_index; // позиция в оригиналната декларация
};
```

## Изисквания
- Използвай C++20 (enum class, constexpr където е възможно, std::string_view)
- Header-only за сега (всичко в .hpp)
- Добави include guards (или #pragma once)
- Помисли: get_type_info може ли да е constexpr? Какво спира?
- Помисли: трябва ли FieldInfo да пази оригиналния source text
  на реда (за после, когато правим Quick Fix)?

## Бонус задача
Добави функция:
```cpp
std::string_view to_string(PrimitiveType type);
```
Която връща човешко-четимо име на типа ("int", "double", "char*" и т.н.)

## Тестване
Напиши в main.cpp прост тест:
```cpp
auto info = get_type_info(PrimitiveType::Double, TargetPlatform::x86_64_linux);
assert(info.size == 8);
assert(info.alignment == 8);
```
