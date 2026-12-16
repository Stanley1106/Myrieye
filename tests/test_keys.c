#include "myrieye/security.h"

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "t.h"

#define KEY_A "0123456789abcdef0123456789abcdef0123456789abcdef"
#define KEY_B "abcdef0123456789abcdef0123456789abcdef0123456789"

static struct my_keys *load_sample(const char *contents, mode_t mode)
{
    char path[] = "/tmp/myrieye-keys-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0)
        exit(2);

    FILE *f = fdopen(fd, "w");
    if (!f || fchmod(fd, mode) < 0 || fputs(contents, f) == EOF || fclose(f) != 0)
        exit(2);

    struct my_keys *keys = my_keys_load(path);
    unlink(path);
    return keys;
}

static void test_valid_keys(void)
{
    struct my_keys *keys = load_sample("a\t" KEY_A "\nb\t" KEY_B "\n", 0600);

    T_ASSERT(keys != NULL);
    T_ASSERT(my_keys_get(keys, "a") != NULL);
    T_ASSERT(my_keys_get(keys, "b") != NULL);
    T_EQ_STR(my_keys_get(keys, "a"), KEY_A);
    T_EQ_STR(my_keys_get(keys, "b"), KEY_B);
    T_ASSERT(my_keys_get(keys, "unknown") == NULL);

    my_keys_free(keys);
}

static void test_invalid_keys(void)
{
    T_ASSERT(load_sample("a\tshort\n", 0600) == NULL);
    T_ASSERT(load_sample("a\t" KEY_A "\na\t" KEY_B "\n", 0600) == NULL);
    T_ASSERT(load_sample("a\t" KEY_A "\nb\t" KEY_A "\n", 0600) == NULL);
    T_ASSERT(load_sample("a\t" KEY_A "\n", 0644) == NULL);
}

int main(void)
{
    T_RUN(test_valid_keys);
    T_RUN(test_invalid_keys);
    T_DONE();
}
