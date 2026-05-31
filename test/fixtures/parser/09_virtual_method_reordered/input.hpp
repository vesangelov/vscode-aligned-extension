// Polymorphic struct with deliberately mis-aligned fields. The synthetic
// vtable (8 bytes at offset 0) is pinned; the optimizer should reorder
// the remaining fields by alignment desc, saving bytes vs the declaration
// order.
struct Renderer {
    char     flag;        // 1B align 1
    double   timestamp;   // 8B align 8
    int      counter;     // 4B align 4
    virtual void render();
};
