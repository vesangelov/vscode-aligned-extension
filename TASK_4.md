# Phase 2, Task 4: CLI Tool

## Цел
Създай CLI инструмент, който:
1. Чете C/C++ source файл
2. Намира struct/class дефиниции
3. Анализира layout-а и предлага оптимизации
4. Извежда резултат в текстов или JSON формат

## Архитектура

```
struct-align-optimizer <input.hpp> [--json] [--platform linux|windows|x86_32]
```

### Компоненти:

#### A. Lightweight Parser (Вариант А)
Файл: `src/parser/lightweight_parser.hpp`

Regex/string-based parser, който извлича struct дефиниции
от source code. НЕ е пълен C++ parser — работи за ~90% от
случаите (прости struct/class с примитивни типове).

Трябва да разпознава:
```cpp
struct Name {
    type field_name;
    type field_name;
};

class Name {
public:
    type field_name;
private:
    type field_name;
};
```

Mapping от string → PrimitiveType:
  "bool" → BOOL
  "char" → CHAR
  "unsigned char" → UCHAR
  "short" → SHORT
  "int" → INT
  "unsigned int" → UINT
  "long" → LONG
  "long long" → LONGLONG
  "float" → FLOAT
  "double" → DOUBLE
  "long double" → LONG_DOUBLE
  "int8_t" → INT8
  "uint8_t" → UINT8
  "int16_t" → INT16
  "uint16_t" → UINT16
  "int32_t" → INT32
  "uint32_t" → UINT32
  "int64_t" → INT64
  "uint64_t" → UINT64
  "size_t" → SIZE_T
  "ptrdiff_t" → PTRDIFF_T
  Pointer types (нещо*) → POINTER

Какво да пропуска:
  - методи (редове с "()")
  - access specifiers (public:, private:, protected:)
  - static members
  - коментари (// и /* */)
  - празни редове
  - конструктори/деструктори

#### B. JSON Reporter
Файл: `src/core/reporter.hpp`

Генерира JSON output за VSCode extension:
```json
{
  "structs": [
    {
      "name": "Order",
      "original": {
        "total_size": 48,
        "total_alignment": 8,
        "total_padding": 16,
        "padding_percentage": 33.3,
        "fields": [
          {
            "name": "order_type",
            "type": "char",
            "size": 1,
            "alignment": 1,
            "offset": 0,
            "padding_before": 0
          }
        ]
      },
      "optimized": {
        "total_size": 32,
        "total_alignment": 8,
        "total_padding": 0,
        "fields": [...]
      },
      "bytes_saved": 16,
      "is_already_optimal": false,
      "suggested_order": ["price", "order_id", "timestamp", "quantity", "venue_id", "order_type", "status"]
    }
  ]
}
```

#### C. Main (CLI entry point)
Файл: `src/main.cpp`

Argument parsing:
  - Positional: input file path
  - --json         : JSON output (default: human-readable text)
  - --platform     : linux (default), windows, x86_32
  - --help         : usage info
  - --version      : version info

#### D. Text Reporter
Human-readable output:
```
=== struct Order (48 bytes) ===
  Platform: x86_64-linux
  Alignment: 8
  Padding: 16 bytes (33.3%)

  Layout:
    [0x00] char      order_type   1B
    [0x01] ----      PADDING      7B
    [0x08] double    price        8B
    [0x10] uint32_t  quantity     4B
    [0x14] char      status       1B
    [0x15] ----      PADDING      3B
    [0x18] uint64_t  order_id     8B
    [0x20] uint16_t  venue_id     2B
    [0x22] ----      PADDING      6B
    [0x28] double    timestamp    8B
    Total: 48 bytes

  ⚡ Suggested reorder (saves 16 bytes → 32 bytes):
    double    price
    uint64_t  order_id
    double    timestamp
    uint32_t  quantity
    uint16_t  venue_id
    char      order_type
    char      status
```

## Файлова структура
```
src/
├── core/
│   ├── types.hpp
│   ├── layout_engine.hpp
│   ├── optimizer.hpp
│   └── reporter.hpp        ← NEW
├── parser/
│   └── lightweight_parser.hpp  ← NEW
└── main.cpp                ← NEW
```

## Стъпки за изпълнение
1. Първо напиши lightweight_parser.hpp
2. После reporter.hpp (text + JSON)
3. Накрая main.cpp, който свързва всичко

## Изисквания
- Компилира се с: g++ -std=c++20 -O2 -o struct-align src/main.cpp
- Всичко header-only (само main.cpp е .cpp)
- JSON output без external библиотеки (ръчно string building)
- Exit code 0 при успех, 1 при грешка
