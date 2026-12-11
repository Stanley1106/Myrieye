#include "myrieye/buf.h"

#include <errno.h>

#include "t.h"

static void test_buf_append_consume(void)
{
    struct my_buf b;
    my_buf_init(&b, 1024);
    T_EQ_I(my_buf_append(&b, "abc", 3), 0);
    T_EQ_I(my_buf_append(&b, "def", 3), 0);
    my_buf_consume(&b, 2);
    T_EQ_U(b.len, 4u);
    T_EQ_MEM(my_buf_ptr(&b), "cdef", 4);
    my_buf_free(&b);
}

static void test_buf_max(void)
{
    struct my_buf b;
    my_buf_init(&b, 8);
    T_EQ_I(my_buf_append(&b, "1234", 4), 0);
    errno = 0;
    T_EQ_I(my_buf_append(&b, "123456789", 9), -1);
    T_EQ_I(errno, ENOBUFS);
    T_EQ_U(b.len, 4u);
    T_EQ_I(my_buf_append(&b, "5678", 4), 0);
    T_EQ_MEM(my_buf_ptr(&b), "12345678", 8);
    my_buf_free(&b);
}

static void test_buf_reserve_commit(void)
{
    struct my_buf b;
    my_buf_init(&b, 1024);
    uint8_t *p = my_buf_reserve(&b, 5);
    T_ASSERT(p != NULL);
    memcpy(p, "hello", 5);
    my_buf_commit(&b, 3);
    T_EQ_U(b.len, 3u);
    T_EQ_MEM(my_buf_ptr(&b), "hel", 3);
    errno = 0;
    T_ASSERT(my_buf_reserve(&b, 1022) == NULL);
    T_EQ_I(errno, ENOBUFS);
    my_buf_free(&b);
}

static void test_buf_compacts(void)
{
    struct my_buf b;
    uint8_t chunk[100];
    memset(chunk, 'x', sizeof chunk);
    my_buf_init(&b, 1024);
    for (int i = 0; i < 1000; i++) {
        if (my_buf_append(&b, chunk, sizeof chunk) != 0)
            T_FAIL("append failed at iteration %d", i);
        my_buf_consume(&b, sizeof chunk);
    }
    T_EQ_U(b.len, 0u);
    T_ASSERT(b.cap <= 1024);
    my_buf_free(&b);
}

static void test_buf_clear_and_free(void)
{
    struct my_buf b;
    my_buf_init(&b, 64);
    T_EQ_I(my_buf_append(&b, "abc", 3), 0);
    my_buf_clear(&b);
    T_EQ_U(b.len, 0u);
    my_buf_free(&b);
    T_ASSERT(b.data == NULL);
    T_EQ_U(b.cap, 0u);
}

int main(void)
{
    T_RUN(test_buf_append_consume);
    T_RUN(test_buf_max);
    T_RUN(test_buf_reserve_commit);
    T_RUN(test_buf_compacts);
    T_RUN(test_buf_clear_and_free);
    T_DONE();
}
