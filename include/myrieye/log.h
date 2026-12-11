#ifndef MYRIEYE_LOG_H
#define MYRIEYE_LOG_H

enum my_log_level { MY_LOG_DEBUG, MY_LOG_INFO, MY_LOG_WARN, MY_LOG_ERROR };

void my_log_set_level(enum my_log_level lvl);
/* Copied, at most 31 chars, e.g. "worker-2". Not thread-safe: call once per process
 * (e.g. right after fork) before starting threads that log. */
void my_log_set_tag(const char *tag);
void my_log_set_fd(int fd); /* default 2; for tests */
void my_log(enum my_log_level lvl, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

#define MY_DEBUG(...) my_log(MY_LOG_DEBUG, __VA_ARGS__)
#define MY_INFO(...) my_log(MY_LOG_INFO, __VA_ARGS__)
#define MY_WARN(...) my_log(MY_LOG_WARN, __VA_ARGS__)
#define MY_ERROR(...) my_log(MY_LOG_ERROR, __VA_ARGS__)

#endif
