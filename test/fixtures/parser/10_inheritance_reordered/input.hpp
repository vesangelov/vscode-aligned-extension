// Derived struct with mis-aligned own fields. The base (16 bytes) is pinned
// at offset 0; the optimizer should reorder the remaining fields by
// alignment, saving bytes vs the declaration order.
struct Base {
    double a;
    double b;
};

struct Renderer : public Base {
    char     flag;
    double   timestamp;
    int      counter;
};
