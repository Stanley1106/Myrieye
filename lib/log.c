#include "myrieye/log.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "myrieye/clock.h"

#define LINE_MAX_LEN 1024

static _Atomic int g_level = MY_LOG_INFO;
static _Atomic int g_fd = 2;
static char g_tag[32] = "";

void my_log_set_level(enum my_log_level lvl)
{
    atomic_store(&g_level, (int)lvl);
}
void my_log_set_fd(int fd)
{
    atomic_store(&g_fd, fd);
}

void my_log_set_tag(const char *tag)
{
    strncpy(g_tag, tag ? tag : "", sizeof g_tag - 1);
    g_tag[sizeof g_tag - 1] = '\0';
}

void my_log(enum my_log_level lvl, const char *fmt, ...)
{
    static const char *const names[] = {"DEBUG", "INFO ", "WARN ", "ERROR"};
    char buf[LINE_MAX_LEN];
    char ts[32];
    va_list ap;
    int n;

    if ((int)lvl < atomic_load(&g_level))
        return;
    my_wall_iso8601(my_wall_ms(), ts);
    n = snprintf(buf, sizeof buf, "%s %s [%s pid=%d tid=%ld] ", ts, names[lvl & 3], g_tag,
                 (int)getpid(), (long)syscall(SYS_gettid));
    if (n < 0)
        return;
    if ((size_t)n >= sizeof buf)
        n = sizeof buf - 1;
    va_start(ap, fmt);
    int m = vsnprintf(buf + n, sizeof buf - (size_t)n, fmt, ap);
    va_end(ap);
    if (m < 0)
        return;
    n += m;
    /* Reserve room for the trailing newline; mark truncation with "...". */
    if ((size_t)n > sizeof buf - 2) {
        n = sizeof buf - 2;
        memcpy(buf + n - 3, "...", 3);
    }
    buf[n++] = '\n';
    ssize_t w = write(atomic_load(&g_fd), buf, (size_t)n);
    (void)w;
}
