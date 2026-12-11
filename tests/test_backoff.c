#include "../agent/backoff.h"

#include <stdlib.h>

#include "t.h"

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

static void test_backoff_sequence(void)
{
    for (unsigned s0 = 1; s0 <= 50; s0++) {
        unsigned seed = s0;
        uint32_t v = backoff_next(0, &seed), tail[10];
        T_EQ_U(v, 1000u);
        for (int i = 0; i < 20; i++) {
            v = backoff_next(v, &seed);
            if (v < 800 || v > 36000)
                T_FAIL("seed %u step %d: %u out of [800, 36000]", s0, i, v);
            if (i >= 10)
                tail[i - 10] = v;
        }
        qsort(tail, 10, sizeof tail[0], cmp_u32);
        if (tail[5] < 24000)
            T_FAIL("seed %u: median after 10 steps is %u", s0, tail[5]);
    }
}

static void test_backoff_jitter_varies(void)
{
    unsigned a = 1, b = 2;
    uint32_t va = 1000, vb = 1000;
    int differ = 0;
    for (int i = 0; i < 10; i++) {
        va = backoff_next(va, &a);
        vb = backoff_next(vb, &b);
        differ |= va != vb;
    }
    T_ASSERT(differ);
}

int main(void)
{
    T_RUN(test_backoff_sequence);
    T_RUN(test_backoff_jitter_varies);
    T_DONE();
}
