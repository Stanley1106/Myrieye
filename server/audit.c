#include "audit.h"

#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

#include "myrieye/buf.h"
#include "myrieye/clock.h"
#include "myrieye/log.h"

int audit_open(const char *path)
{
    return open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0640);
}

static void append_escaped(struct my_buf *b, const char *s)
{
    for (; *s; s++) {
        const char *esc = NULL;
        switch (*s) {
        case '\\':
            esc = "\\\\";
            break;
        case '\t':
            esc = "\\t";
            break;
        case '\n':
            esc = "\\n";
            break;
        case '\r':
            esc = "\\r";
            break;
        }
        if (esc)
            my_buf_append(b, esc, 2);
        else
            my_buf_append(b, s, 1);
    }
}

void audit_task(int fd, const struct task *t)
{
    char ts[32], head[256];
    struct my_buf line;
    my_wall_iso8601(my_wall_ms(), ts);
    int n = snprintf(head, sizeof head, "%s\t%u\t%s\t%s\t%s\t%d\t%u\t", ts, t->id, t->machine_id,
                     t->hostname, my_task_state_name(t->state), t->exit_code, t->duration_ms);
    my_buf_init(&line, sizeof head + 2 * MY_MAX_CMD + 2);
    my_buf_append(&line, head, n < (int)sizeof head ? (size_t)n : sizeof head - 1);
    append_escaped(&line, t->command);
    my_buf_append(&line, "\n", 1);
    if (write(fd, my_buf_ptr(&line), line.len) != (ssize_t)line.len)
        MY_WARN("audit write failed for task %u", t->id);
    my_buf_free(&line);
}
