#include <stdint.h>

struct Order {
    char     order_type;
    double   price;
    uint32_t quantity;
    uint64_t order_id;
};
