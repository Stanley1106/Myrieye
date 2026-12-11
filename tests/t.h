#ifndef MYRIEYE_TESTS_T_H
#define MYRIEYE_TESTS_T_H

#include <stdio.h>
#include <string.h>

static int t_failures;

#define T_FAIL(...)                                                                                \
    do {                                                                                           \
        t_failures++;                                                                              \
        fprintf(stderr, "  %s:%d: ", __FILE__, __LINE__);                                          \
        fprintf(stderr, __VA_ARGS__);                                                              \
        fputc('\n', stderr);                                                                       \
        return;                                                                                    \
    } while (0)

#define T_ASSERT(cond)                                                                             \
    do {                                                                                           \
        if (!(cond))                                                                               \
            T_FAIL("assertion failed: %s", #cond);                                                 \
    } while (0)

#define T_EQ_U(a, b)                                                                               \
    do {                                                                                           \
        unsigned long long t_a = (a), t_b = (b);                                                   \
        if (t_a != t_b)                                                                            \
            T_FAIL("%s == %s: %llu != %llu", #a, #b, t_a, t_b);                                    \
    } while (0)

#define T_EQ_I(a, b)                                                                               \
    do {                                                                                           \
        long long t_a = (a), t_b = (b);                                                            \
        if (t_a != t_b)                                                                            \
            T_FAIL("%s == %s: %lld != %lld", #a, #b, t_a, t_b);                                    \
    } while (0)

#define T_EQ_STR(a, b)                                                                             \
    do {                                                                                           \
        const char *t_a = (a), *t_b = (b);                                                         \
        if (strcmp(t_a, t_b) != 0)                                                                 \
            T_FAIL("%s == %s: \"%s\" != \"%s\"", #a, #b, t_a, t_b);                                \
    } while (0)

#define T_EQ_MEM(a, b, n)                                                                          \
    do {                                                                                           \
        if (memcmp((a), (b), (n)) != 0)                                                            \
            T_FAIL("memory differs: %s vs %s (%zu bytes)", #a, #b, (size_t)(n));                   \
    } while (0)

#define T_RUN(fn)                                                                                  \
    do {                                                                                           \
        int t_before = t_failures;                                                                 \
        fn();                                                                                      \
        printf("%-40s %s\n", #fn, t_failures == t_before ? "PASS" : "FAIL");                       \
    } while (0)

#define T_DONE() return t_failures ? 1 : 0

#endif
