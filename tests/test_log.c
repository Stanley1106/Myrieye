#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

#include "myrieye/clock.h"
#include "myrieye/log.h"
#include "t.h"

static void test_log_line_format(void)
{
    int p[2];
    char line[2048];
    T_ASSERT(pipe(p) == 0);
    my_log_set_level(MY_LOG_DEBUG);
    my_log_set_fd(p[1]);
    my_log_set_tag("unit");
    MY_INFO("hello %d", 7);
    ssize_t n = read(p[0], line, sizeof line - 1);
    close(p[0]);
    close(p[1]);
    T_ASSERT(n > 0);
    line[n] = '\0';
    T_ASSERT(strstr(line, " INFO  [unit pid=") != NULL);
    T_ASSERT(strstr(line, "] hello 7\n") != NULL);
}

static void test_log_level_filter(void)
{
    int p[2];
    char c;
    T_ASSERT(pipe(p) == 0);
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    my_log_set_fd(p[1]);
    my_log_set_level(MY_LOG_WARN);
    MY_INFO("x");
    ssize_t n = read(p[0], &c, 1);
    int e = errno;
    my_log_set_level(MY_LOG_DEBUG);
    close(p[0]);
    close(p[1]);
    T_EQ_I(n, -1);
    T_EQ_I(e, EAGAIN);
}

static void test_log_truncates_long(void)
{
    int p[2];
    static char msg[4001], line[8192];
    T_ASSERT(pipe(p) == 0);
    memset(msg, 'a', sizeof msg - 1);
    my_log_set_level(MY_LOG_DEBUG);
    my_log_set_fd(p[1]);
    MY_ERROR("%s", msg);
    ssize_t n = read(p[0], line, sizeof line);
    close(p[0]);
    close(p[1]);
    T_ASSERT(n > 0 && n <= 1024);
    T_ASSERT(n >= 4 && memcmp(line + n - 4, "...\n", 4) == 0);
}

static void test_wall_iso8601(void)
{
    char b[32];
    my_wall_iso8601(0, b);
    T_EQ_STR(b, "1970-01-01T00:00:00.000Z");
    my_wall_iso8601(1796997785123ULL, b);
    T_EQ_STR(b, "2026-12-11T14:03:05.123Z");
}

static void dirty_stack(void)
{
    volatile char junk[512];
    for (size_t i = 0; i < sizeof junk; i++)
        junk[i] = (char)0xAA;
}

static void test_wall_iso8601_writes_no_garbage(void)
{
    char b[32];
    memset(b, 0, sizeof b);
    dirty_stack();
    my_wall_iso8601(0, b);
    for (size_t i = 24; i < sizeof b; i++)
        T_EQ_U((unsigned char)b[i], 0u);
}

static void test_clock_monotonic(void)
{
    uint64_t a = my_now_us(), b = my_now_us();
    T_ASSERT(b >= a);
    T_ASSERT(my_now_ms() <= my_now_us() / 1000u + 1u);
    T_ASSERT(my_wall_ms() > 1700000000000ULL);
}

int main(void)
{
    T_RUN(test_log_line_format);
    T_RUN(test_log_level_filter);
    T_RUN(test_log_truncates_long);
    T_RUN(test_wall_iso8601);
    T_RUN(test_wall_iso8601_writes_no_garbage);
    T_RUN(test_clock_monotonic);
    T_DONE();
}
