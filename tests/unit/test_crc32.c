/* CRC-32 against published check values and the bitwise reference. */
#include "harness.h"

#include "crc32.h"

#include <stdint.h>

static uint32_t crc_str(const char *s)
{
    return crc32(s, strlen(s));
}

TEST(known_vectors)
{
    CHECK_EQ_U(crc_str(""), 0x00000000u);
    CHECK_EQ_U(crc_str("a"), 0xE8B7BE43u);
    CHECK_EQ_U(crc_str("abc"), 0x352441C2u);
    CHECK_EQ_U(crc_str("123456789"), 0xCBF43926u); /* the standard "check" value */
    CHECK_EQ_U(crc_str("message digest"), 0x20159D7Fu);
    CHECK_EQ_U(crc_str("The quick brown fox jumps over the lazy dog"), 0x414FA339u);
}

TEST(byte_patterns)
{
    uint8_t zeros[32], ones[32], ramp[256];
    memset(zeros, 0x00, sizeof zeros);
    memset(ones, 0xFF, sizeof ones);
    for (int i = 0; i < 256; i++)
        ramp[i] = (uint8_t)i;
    CHECK_EQ_U(crc32(zeros, sizeof zeros), 0x190A55ADu);
    CHECK_EQ_U(crc32(ones, sizeof ones), 0xFF6CAB0Bu);
    CHECK_EQ_U(crc32(ramp, sizeof ramp), 0x29058C73u);
}

/* Splitting the input anywhere must not change the result. */
TEST(incremental_equals_one_shot)
{
    const char *msg = "The quick brown fox jumps over the lazy dog";
    size_t n = strlen(msg);
    uint32_t whole = crc32(msg, n);
    for (size_t cut = 0; cut <= n; cut++) {
        uint32_t c = crc32_update(0, msg, cut);
        c = crc32_update(c, msg + cut, n - cut);
        CHECK_EQ_U(c, whole);
    }
}

/* The sliced fast path must agree with the bit-at-a-time definition for every
 * length and alignment, including the byte-wise tail. */
TEST(fast_path_matches_reference)
{
    static uint8_t buf[4096 + 16];
    uint32_t x = 0x12345678u;
    for (size_t i = 0; i < sizeof buf; i++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        buf[i] = (uint8_t)x;
    }
    int mismatches = 0;
    for (size_t align = 0; align < 8; align++)
        for (size_t len = 0; len < 300; len++)
            if (crc32(buf + align, len) != crc32_bitwise(0, buf + align, len))
                mismatches++;
    CHECK_EQ(mismatches, 0);
    CHECK_EQ_U(crc32(buf, 4096), crc32_bitwise(0, buf, 4096));
}

int main(void)
{
    RUN(known_vectors);
    RUN(byte_patterns);
    RUN(incremental_equals_one_shot);
    RUN(fast_path_matches_reference);
    return HARNESS_DONE();
}
