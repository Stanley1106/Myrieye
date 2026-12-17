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
#include "myrieye/log.h"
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

/* Debug only: MYRIEYE_KEYLOG names an NSS key log file so Wireshark can
 * decrypt captured traffic. Forked workers inherit the O_APPEND descriptor. */
static int keylog_fd = -1;

static void keylog_write(const SSL *ssl, const char *line)
{
    (void)ssl;
    char buf[512];
    int n = snprintf(buf, sizeof buf, "%s\n", line);
    if (n > 0 && (size_t)n < sizeof buf && write(keylog_fd, buf, (size_t)n) < 0)
        MY_WARN("MYRIEYE_KEYLOG write failed: %s", strerror(errno));
}

static void keylog_setup(SSL_CTX *ctx)
{
    const char *path = getenv("MYRIEYE_KEYLOG");
    if (!path || !path[0])
        return;
    if (keylog_fd < 0) {
        keylog_fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        if (keylog_fd < 0) {
            MY_WARN("MYRIEYE_KEYLOG %s: %s; TLS secrets not logged", path, strerror(errno));
            return;
        }
        MY_WARN("MYRIEYE_KEYLOG is set: TLS secrets are written to %s (debug only)", path);
    }
    SSL_CTX_set_keylog_callback(ctx, keylog_write);
}

static SSL_CTX *tls_context(const SSL_METHOD *method)
{
    SSL_CTX *ctx = SSL_CTX_new(method);
    if (!ctx)
        return NULL;
    if (!SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION) ||
        !SSL_CTX_set_max_proto_version(ctx, TLS1_3_VERSION)) {
        SSL_CTX_free(ctx);
        return NULL;
    }
    SSL_CTX_set_options(ctx, SSL_OP_NO_TICKET | SSL_OP_NO_COMPRESSION);
    SSL_CTX_set_session_cache_mode(ctx, SSL_SESS_CACHE_OFF);
    SSL_CTX_set_mode(ctx, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
    SSL_CTX_set_max_early_data(ctx, 0);
    keylog_setup(ctx);
    return ctx;
}

SSL_CTX *my_tls_server(const char *cert, const char *key)
{
    SSL_CTX *ctx = tls_context(TLS_server_method());
    if (!ctx)
        return NULL;
    SSL_CTX_set_num_tickets(ctx, 0);
    if (SSL_CTX_use_certificate_chain_file(ctx, cert) != 1 ||
        SSL_CTX_use_PrivateKey_file(ctx, key, SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_check_private_key(ctx) != 1) {
        SSL_CTX_free(ctx);
        return NULL;
    }
    return ctx;
}

SSL_CTX *my_tls_client(const char *ca)
{
    SSL_CTX *ctx = tls_context(TLS_client_method());
    if (!ctx)
        return NULL;
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL);
    if (SSL_CTX_load_verify_locations(ctx, ca, NULL) != 1) {
        SSL_CTX_free(ctx);
        return NULL;
    }
    return ctx;
}

int my_tls_retry(SSL *ssl, int rc)
{
    switch (SSL_get_error(ssl, rc)) {
    case SSL_ERROR_WANT_READ:
        return POLLIN;
    case SSL_ERROR_WANT_WRITE:
        return POLLOUT;
    default:
        errno = EPROTO;
        return -1;
    }
}

int my_tls_wait(int fd, int events, uint64_t deadline)
{
    for (;;) {
        uint64_t now = my_now_ms();
        if (now >= deadline) {
            errno = ETIMEDOUT;
            return -1;
        }
        struct pollfd p = {.fd = fd, .events = (short)events};
        int n = poll(&p, 1, (int)(deadline - now));
        if (n > 0)
            return 0;
        if (n < 0 && errno == EINTR)
            continue;
        if (!n)
            errno = ETIMEDOUT;
        return -1;
    }
}

SSL *my_tls_connect(SSL_CTX *ctx, int fd, const char *name, int timeout_ms)
{
    SSL *ssl = SSL_new(ctx);
    unsigned char ip[16];
    if (!ssl)
        goto fail;
    if (my_set_nonblock(fd) < 0 || SSL_set_fd(ssl, fd) != 1)
        goto fail;
    if (inet_pton(AF_INET, name, ip) == 1 || inet_pton(AF_INET6, name, ip) == 1) {
        if (X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl), name) != 1)
            goto fail;
    } else {
        X509_VERIFY_PARAM_set_hostflags(SSL_get0_param(ssl), X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
        if (SSL_set1_host(ssl, name) != 1 || SSL_set_tlsext_host_name(ssl, name) != 1)
            goto fail;
    }
    uint64_t deadline = my_now_ms() + (uint64_t)timeout_ms;
    for (;;) {
        ERR_clear_error();
        int rc = SSL_connect(ssl);
        if (rc == 1 && SSL_get_verify_result(ssl) == X509_V_OK)
            return ssl;
        int ev = my_tls_retry(ssl, rc);
        if (ev < 0 || my_tls_wait(fd, ev, deadline) < 0)
            break;
    }
fail:
    SSL_free(ssl);
    errno = EACCES;
    return NULL;
}
