typedef uint64_t Timestamp;
typedef int32_t  OrderId;

struct Trade {
    char       symbol;
    Timestamp  ts;
    OrderId    id;
    double     price;
};
