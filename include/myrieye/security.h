#ifndef MYRIEYE_SECURITY_H
#define MYRIEYE_SECURITY_H

#include <openssl/ssl.h>
#include "myrieye/msg.h"

#define MY_KEY_HEX_LEN 48
struct my_keys;
struct my_keys *my_keys_load(const char *path);
void my_keys_free(struct my_keys *keys);
const char *my_keys_get(const struct my_keys *keys, const char *machine_id);
SSL_CTX *my_tls_server(const char *cert, const char *key);
SSL_CTX *my_tls_client(const char *ca);
SSL *my_tls_connect(SSL_CTX *ctx, int fd, const char *name, int timeout_ms);
/* Return poll events for a retry, or -1 for a fatal TLS error. */
int my_tls_retry(SSL *ssl, int rc);
int my_tls_wait(int fd, int events, uint64_t deadline);
#endif
