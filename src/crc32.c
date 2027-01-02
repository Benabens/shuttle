/*
 * crc32.c - table-driven CRC-32 using "slicing by 8".
 *
 * The classic byte-wise algorithm needs one table lookup per input byte and
 * every step depends on the previous one. Slicing by 8 precomputes eight
 * tables so that eight input bytes are folded in with eight independent
 * lookups, which roughly quadruples throughput. Tables are built once, on
 * first use, under pthread_once.
 */
#include "crc32.h"

#include <pthread.h>

#define CRC32_POLY 0xEDB88320u

static uint32_t table[8][256];
static pthread_once_t table_once = PTHREAD_ONCE_INIT;

static void build_tables(void)
{
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++)
            c = (c & 1u) ? CRC32_POLY ^ (c >> 1) : c >> 1;
        table[0][i] = c;
    }
    /* table[s][i] is the CRC of byte i followed by s zero bytes. */
    for (uint32_t i = 0; i < 256; i++)
        for (int s = 1; s < 8; s++)
            table[s][i] = (table[s - 1][i] >> 8) ^ table[0][table[s - 1][i] & 0xFFu];
}

static inline uint32_t load_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
           (uint32_t)p[3] << 24;
}

uint32_t crc32_update(uint32_t crc, const void *data, size_t len)
{
    const uint8_t *p = data;
    uint32_t c = ~crc;

    pthread_once(&table_once, build_tables);

    while (len >= 8) {
        uint32_t lo = c ^ load_le32(p);
        uint32_t hi = load_le32(p + 4);
        c = table[7][lo & 0xFFu] ^ table[6][(lo >> 8) & 0xFFu] ^
            table[5][(lo >> 16) & 0xFFu] ^ table[4][lo >> 24] ^
            table[3][hi & 0xFFu] ^ table[2][(hi >> 8) & 0xFFu] ^
            table[1][(hi >> 16) & 0xFFu] ^ table[0][hi >> 24];
        p += 8;
        len -= 8;
    }
    while (len--)
        c = table[0][(c ^ *p++) & 0xFFu] ^ (c >> 8);
    return ~c;
}

uint32_t crc32(const void *data, size_t len)
{
    return crc32_update(0, data, len);
}

uint32_t crc32_bitwise(uint32_t crc, const void *data, size_t len)
{
    const uint8_t *p = data;
    uint32_t c = ~crc;
    while (len--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++)
            c = (c & 1u) ? CRC32_POLY ^ (c >> 1) : c >> 1;
    }
    return ~c;
}
