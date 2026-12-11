#include "exec.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "myrieye/buf.h"
#include "myrieye/clock.h"

static void child(const char *command, int out_fd)
{
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL); /* the agent blocks SIGINT/SIGTERM in its threads */
    signal(SIGPIPE, SIG_DFL);
    setpgid(0, 0);
    int null = open("/dev/null", O_RDONLY);
    if (null >= 0)
        dup2(null, 0);
    dup2(out_fd, 1);
    dup2(out_fd, 2);
    execl("/bin/sh", "sh", "-c", command, (char *)NULL);
    _exit(127);
}

static int remaining_ms(uint64_t deadline)
{
    uint64_t now = my_now_ms();
    return now >= deadline ? 0 : (int)(deadline - now);
}

/* Reads output until EOF or the deadline. Returns 1 on EOF, 0 at the deadline. */
static int collect(int fd, uint64_t deadline, struct my_buf *b, uint8_t *flags)
{
    char tmp[8192];
    struct pollfd p = {.fd = fd, .events = POLLIN};
    for (;;) {
        int ms = remaining_ms(deadline);
        if (ms == 0)
            return 0;
        int n = poll(&p, 1, ms);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return 0;
        ssize_t r = read(fd, tmp, sizeof tmp);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return 1;
        size_t room = MY_MAX_OUTPUT - b->len, keep = (size_t)r < room ? (size_t)r : room;
        if (keep)
            my_buf_append(b, tmp, keep);
        if (keep < (size_t)r)
            *flags |= MY_EXEC_TRUNCATED;
    }
}

/* Waits for pid until the deadline. Returns 1 with *st set, 0 at the deadline. */
static int wait_until(pid_t pid, uint64_t deadline, int *st)
{
    for (;;) {
        pid_t r = waitpid(pid, st, WNOHANG);
        if (r == pid)
            return 1;
        if (r < 0 && errno != EINTR)
            return 1; /* not our child any more; nothing to wait for */
        if (remaining_ms(deadline) == 0)
            return 0;
        struct timespec ts = {0, 10 * 1000 * 1000};
        nanosleep(&ts, NULL);
    }
}

int exec_run(const char *command, uint32_t timeout_ms, struct exec_out *o)
{
    memset(o, 0, sizeof *o);
    int p[2];
    if (pipe2(p, O_CLOEXEC) < 0)
        return -1;
    uint64_t start = my_now_ms(), deadline = start + timeout_ms;
    pid_t pid = fork();
    if (pid < 0) {
        int e = errno;
        close(p[0]);
        close(p[1]);
        errno = e;
        return -1;
    }
    if (pid == 0)
        child(command, p[1]);
    setpgid(pid, pid); /* also in the parent, so the kill below never races the child */
    close(p[1]);

    struct my_buf b;
    int st = 0;
    my_buf_init(&b, MY_MAX_OUTPUT);
    int done = collect(p[0], deadline, &b, &o->flags) && wait_until(pid, deadline, &st);
    if (!done) {
        kill(-pid, SIGKILL);
        o->flags |= MY_EXEC_TIMED_OUT;
        waitpid(pid, &st, 0);
    }
    close(p[0]);

    if (o->flags & MY_EXEC_TIMED_OUT)
        o->exit_code = -1;
    else if (WIFSIGNALED(st))
        o->exit_code = 128 + WTERMSIG(st);
    else
        o->exit_code = WEXITSTATUS(st);
    o->duration_ms = (uint32_t)(my_now_ms() - start);
    if (b.len) {
        o->out = malloc(b.len);
        if (o->out) {
            memcpy(o->out, my_buf_ptr(&b), b.len);
            o->out_len = (uint32_t)b.len;
        }
    }
    my_buf_free(&b);
    return 0;
}

void exec_out_free(struct exec_out *o)
{
    free(o->out);
    o->out = NULL;
    o->out_len = 0;
}
