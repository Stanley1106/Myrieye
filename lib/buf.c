#include "myrieye/buf.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define BUF_MIN_CAP 256u

void my_buf_init(struct my_buf *b, size_t max)
{
    memset(b, 0, sizeof *b);
    b->max = max;
}

void my_buf_free(struct my_buf *b)
{
    free(b->data);
    my_buf_init(b, b->max);
}

static void compact(struct my_buf *b)
{
    if (b->off == 0)
        return;
    if (b->len)
        memmove(b->data, b->data + b->off, b->len);
    b->off = 0;
}

uint8_t *my_buf_reserve(struct my_buf *b, size_t n)
{
    if (n > b->max - b->len) {
        errno = ENOBUFS;
        return NULL;
    }
    if (b->off + b->len + n <= b->cap)
        return b->data + b->off + b->len;
    compact(b);
    if (b->len + n <= b->cap)
        return b->data + b->len;
    size_t cap = b->cap ? b->cap : BUF_MIN_CAP;
    while (cap < b->len + n)
        cap = cap > b->max / 2 ? b->max : cap * 2;
    if (cap > b->max)
        cap = b->max;
    uint8_t *p = realloc(b->data, cap);
    if (!p) {
        errno = ENOMEM;
        return NULL;
    }
    b->data = p;
    b->cap = cap;
    return b->data + b->len;
}

void my_buf_commit(struct my_buf *b, size_t n)
{
    b->len += n;
}

int my_buf_append(struct my_buf *b, const void *p, size_t n)
{
    uint8_t *dst = my_buf_reserve(b, n);
    if (!dst)
        return -1;
    if (n)
        memcpy(dst, p, n);
    b->len += n;
    return 0;
}

void my_buf_consume(struct my_buf *b, size_t n)
{
    if (n >= b->len) {
        b->off = 0;
        b->len = 0;
        return;
    }
    b->off += n;
    b->len -= n;
    if (b->off > b->cap / 2)
        compact(b);
}

void my_buf_clear(struct my_buf *b)
{
    b->off = 0;
    b->len = 0;
}
