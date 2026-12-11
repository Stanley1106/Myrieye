#ifndef MYRIEYE_CRC32_H
#define MYRIEYE_CRC32_H

#include <stddef.h>
#include <stdint.h>

/* IEEE 802.3 CRC32 (reflected, poly 0xEDB88320). Start with crc = 0; chainable. */
uint32_t my_crc32(uint32_t crc, const void *data, size_t len);

#endif
