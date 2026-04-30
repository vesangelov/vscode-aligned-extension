# Phase 1, Task 3: LayoutOptimizer

## Цел
Създай optimizer, който приема вектор от FieldInfo (оригиналната подредба),
намира оптималната подредба за минимален padding, и връща сравнителен
анализ "преди vs после".

## Файл: src/core/optimizer.hpp

### 1. Struct `OptimizationResult`

```cpp
struct OptimizationResult {
    StructLayout original;          // layout с оригиналната подредба
    StructLayout optimized;         // layout с оптималната подредба
    std::vector<FieldInfo> optimized_fields; // полетата в нов ред
    std::size_t bytes_saved;        // спестени байтове
    bool is_already_optimal;        // true ако няма какво да се подобри
};
```

### 2. Функция `optimizeLayout`

```cpp
OptimizationResult optimizeLayout(const std::string& struct_name,
                                  const std::vector<FieldInfo>& fields,
                                  TargetPlatform platform);
```

Стъпки:
1. Изчисли оригиналния layout с `computeLayout`
2. Сортирай копие на полетата по оптимален ред
3. Изчисли оптимизирания layout с `computeLayout`
4. Сравни и попълни `OptimizationResult`

### 3. Алгоритъм за сортиране

Основната стратегия е: **сортирай по alignment descending, при
еднакъв alignment — по size descending**.

```cpp
std::sort(optimized_fields.begin(), optimized_fields.end(),
    [](const FieldInfo& a, const FieldInfo& b) {
        if (a.type_info.alignment != b.type_info.alignment)
            return a.type_info.alignment > b.type_info.alignment;
        return a.type_info.size > b.type_info.size;
    });
```

Помисли: Защо сортираме по alignment, а не по size?
Отговор: Защото alignment определя колко padding е нужен.
Поле с size=8,align=8 след поле с size=1,align=1 ще генерира
7 байта padding. Ако поставим 8-align полетата първи, следващите
4-align полета не добавят padding (4 се дели на 4), и т.н.

### 4. Примери за тестване

**Пример 1: BadOrder → GoodOrder**
```
Input:  { char a, double b, int c, char d }
Output: { double b, int c, char a, char d }
original:  24 bytes (10 padding)
optimized: 16 bytes (2 padding)
saved: 8 bytes
```

**Пример 2: Вече оптимален**
```
Input:  { double x, int y, char z }
Output: { double x, int y, char z }  // същият ред
saved: 0 bytes
is_already_optimal: true
```

**Пример 3: Fintech struct**
```
Input:  {
    char     order_type,     // 1B
    double   price,          // 8B
    uint32_t quantity,       // 4B
    char     status,         // 1B
    uint64_t order_id,       // 8B
    uint16_t venue_id,       // 2B
    double   timestamp       // 8B
}
Изчисли ръчно: колко е оригиналният размер?
Колко е оптимизираният?
```

## Изисквания
- Header-only, inline функции
- Не мутирай оригиналния вектор — работи с копие
- Запази original_index в FieldInfo за да знаеш кое поле
  къде е било преди (нужно за VSCode Quick Fix по-късно)
- Помисли: стабилен ли е std::sort? Ако два полета имат
  еднакъв alignment и size, запазва ли се оригиналният им ред?
  Ако не — какво трябва да ползваш вместо std::sort?

## Бонус
Добави helper функция:

```cpp
inline double paddingPercentage(const StructLayout& layout) {
    // Връща процент padding от общия размер
}
```

## Тестване
Напиши тестове за трите примера горе. За Пример 3
(fintech struct), изчисли очакваните стойности ръчно
преди да пишеш assert-ите.
