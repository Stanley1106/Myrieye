#ifndef MYRIEYE_SECURITY_H
#define MYRIEYE_SECURITY_H

#include <openssl/ssl.h>
#include "myrieye/msg.h"

#define MY_KEY_HEX_LEN 48
struct my_keys;
struct my_keys *my_keys_load(const char *path);
void my_keys_free(struct my_keys *keys);
const char *my_keys_get(const struct my_keys *keys, const char *machine_id);
#endif
