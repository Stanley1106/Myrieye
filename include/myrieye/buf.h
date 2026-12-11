#ifndef MYRIEYE_BUF_H
#define MYRIEYE_BUF_H

#include <stddef.h>
#include <stdint.h>

/* Growable byte buffer with a hard size cap. Live bytes are data[off .. off+len). */
struct my_buf {
    uint8_t *data;
    size_t off, len, cap, max;
};

void my_buf_init(struct my_buf *b, size_t max); /* no allocation yet */
void my_buf_free(struct my_buf *b);
/* -1 with errno ENOBUFS if len + n would exceed max (buffer unchanged). */
int my_buf_append(struct my_buf *b, const void *p, size_t n);
/* Ensure n writable bytes at the tail; NULL with errno ENOBUFS or ENOMEM. */
uint8_t *my_buf_reserve(struct my_buf *b, size_t n);
void my_buf_commit(struct my_buf *b, size_t n);  /* after writing into reserve() */
void my_buf_consume(struct my_buf *b, size_t n); /* drop n bytes from the front */
void my_buf_clear(struct my_buf *b);

static inline uint8_t *my_buf_ptr(const struct my_buf *b)
{
    return b->data + b->off;
}

#endif
