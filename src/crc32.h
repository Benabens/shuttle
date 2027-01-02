/*
 * crc32.h - CRC-32 (IEEE 802.3, reflected polynomial 0xEDB88320).
 *
 * This is the checksum used by zlib, gzip, PNG and Ethernet, so values can be
 * cross-checked with any of those tools. The update function is chainable:
 *
 *     uint32_t c = 0;
 *     c = crc32_update(c, part1, n1);
 *     c = crc32_update(c, part2, n2);   // == crc32(whole, n1 + n2)
 */
#ifndef SHUTTLE_CRC32_H
#define SHUTTLE_CRC32_H

#include <stddef.h>
#include <stdint.h>

/* Continue a CRC over len more bytes; start from 0. Thread-safe. */
uint32_t crc32_update(uint32_t crc, const void *data, size_t len);

/* CRC of one buffer. */
uint32_t crc32(const void *data, size_t len);

/* Bit-at-a-time reference implementation, used to validate the fast path. */
uint32_t crc32_bitwise(uint32_t crc, const void *data, size_t len);

#endif
