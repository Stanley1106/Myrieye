#include "myrieye/proto.h"

struct op_info {
    uint16_t op;
    uint32_t max_body;
    const char *name;
};

static const struct op_info op_table[] = {
#define MY_X_INFO(n, v, m) {v, m, #n},
    MY_OPCODES(MY_X_INFO)
#undef MY_X_INFO
};

static const struct op_info *op_find(uint16_t op)
{
    for (size_t i = 0; i < sizeof op_table / sizeof op_table[0]; i++)
        if (op_table[i].op == op)
            return &op_table[i];
    return NULL;
}

const char *my_op_name(uint16_t op)
{
    const struct op_info *i = op_find(op);
    return i ? i->name : "UNKNOWN";
}

uint32_t my_op_max_body(uint16_t op)
{
    const struct op_info *i = op_find(op);
    return i ? i->max_body : MY_MAX_BODY;
}
