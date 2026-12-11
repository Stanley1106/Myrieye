#include "myrieye/dispatch.h"

#include <string.h>

const struct my_handler *my_handler_find(const struct my_handler *tbl, size_t n, uint16_t op)
{
    for (size_t i = 0; i < n; i++)
        if (tbl[i].op == op)
            return &tbl[i];
    return NULL;
}

int my_constant_time_eq(const char *a, const char *b)
{
    size_t la = strlen(a), lb = strlen(b);
    size_t n = la > lb ? la : lb;
    unsigned char diff = (unsigned char)(la != lb);
    for (size_t i = 0; i < n; i++) {
        unsigned char ca = i < la ? (unsigned char)a[i] : 0;
        unsigned char cb = i < lb ? (unsigned char)b[i] : 0;
        diff |= (unsigned char)(ca ^ cb);
    }
    return diff == 0;
}
