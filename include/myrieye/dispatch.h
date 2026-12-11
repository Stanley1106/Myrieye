#ifndef MYRIEYE_DISPATCH_H
#define MYRIEYE_DISPATCH_H

#include <stddef.h>
#include <stdint.h>

#include "myrieye/proto.h"

typedef int (*my_handler_fn)(void *ctx, const struct my_hdr *hdr, const uint8_t *body);

struct my_handler {
    uint16_t op;
    my_handler_fn fn;
};

const struct my_handler *my_handler_find(const struct my_handler *tbl, size_t n, uint16_t op);
/* 1 if equal. Time depends only on the lengths, not on where the strings differ. */
int my_constant_time_eq(const char *a, const char *b);

#endif
