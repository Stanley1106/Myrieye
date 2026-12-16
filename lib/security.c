#include "myrieye/security.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "myrieye/clock.h"
#include "myrieye/net.h"

struct key_entry {
    char id[MY_STR], key[MY_STR];
};
struct my_keys {
    size_t n;
    struct key_entry entries[MY_MAX_HOSTS];
};

void my_keys_free(struct my_keys *keys)
{
    if (keys) {
        OPENSSL_cleanse(keys, sizeof *keys);
        free(keys);
    }
}

const char *my_keys_get(const struct my_keys *keys, const char *machine_id)
{
    if (keys)
        for (size_t i = 0; i < keys->n; i++)
            if (!strcmp(keys->entries[i].id, machine_id))
                return keys->entries[i].key;
    return NULL;
}

struct my_keys *my_keys_load(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return NULL;
    struct stat st;
    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid() ||
        (st.st_mode & 077) != 0) {
        close(fd);
        errno = EACCES;
        return NULL;
    }
    FILE *f = fdopen(fd, "r");
    if (!f) {
        close(fd);
        return NULL;
    }
    struct my_keys *keys = calloc(1, sizeof *keys);
    char line[256] = {0};
    if (!keys) {
        fclose(f);
        return NULL;
    }
    while (fgets(line, sizeof line, f)) {
        size_t len = strlen(line);
        if (!len || line[len - 1] != '\n')
            goto bad;
        line[--len] = 0;
        if (!len || line[0] == '#')
            continue;
        char *tab = strchr(line, '\t');
        if (!tab)
            goto bad;
        *tab++ = 0;
        if (!*line || strlen(line) >= MY_STR || strlen(tab) != MY_KEY_HEX_LEN ||
            strspn(tab, "0123456789abcdef") != MY_KEY_HEX_LEN || strpbrk(line, "\r\t") ||
            keys->n == MY_MAX_HOSTS || my_keys_get(keys, line))
            goto bad;
        for (size_t i = 0; i < keys->n; i++)
            if (!strcmp(keys->entries[i].key, tab))
                goto bad;
        strcpy(keys->entries[keys->n].id, line);
        strcpy(keys->entries[keys->n++].key, tab);
        OPENSSL_cleanse(line, sizeof line);
    }
    if (ferror(f) || !keys->n)
        goto bad;
    OPENSSL_cleanse(line, sizeof line);
    fclose(f);
    return keys;
bad:
    OPENSSL_cleanse(line, sizeof line);
    fclose(f);
    my_keys_free(keys);
    errno = EINVAL;
    return NULL;
}
