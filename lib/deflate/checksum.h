// The checksums around DEFLATE streams: CRC-32 of gzip (RFC 1952), Adler-32 of zlib (RFC 1950)
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_DEFLATE_CHECKSUM_H
#define LIB_DEFLATE_CHECKSUM_H

#include <stddef.h>
#include <stdint.h>

namespace flate {

struct Crc32Tables {
    uint32_t v[8][256] = {};
    constexpr Crc32Tables() {
        for (uint32_t i = 0u; i < 256u; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = c & 1u ? 0xEDB88320u ^ c >> 1 : c >> 1;
            v[0][i] = c;
        }
        for (int t = 1; t < 8; ++t)
            for (uint32_t i = 0u; i < 256u; ++i) v[t][i] = v[t - 1][i] >> 8 ^ v[0][v[t - 1][i] & 0xFFu];
    }
};
inline constexpr Crc32Tables kCrc32;

// Both go on with the sum of the bytes before; a new one starts with 0, and Adler-32 with 1
inline uint32_t crc32(uint32_t crc, const uint8_t* p, size_t n) {
    const auto& t = kCrc32.v;
    uint32_t c = ~crc;
    for (; n >= 8u; p += 8, n -= 8u) {
        c ^= p[0] | uint32_t{p[1]} << 8 | uint32_t{p[2]} << 16 | uint32_t{p[3]} << 24;
        c = t[7][c & 0xFFu] ^ t[6][c >> 8 & 0xFFu] ^ t[5][c >> 16 & 0xFFu] ^ t[4][c >> 24] ^ t[3][p[4]] ^ t[2][p[5]] ^ t[1][p[6]] ^ t[0][p[7]];
    }
    for (; n > 0u; ++p, --n) c = t[0][(c ^ *p) & 0xFFu] ^ c >> 8;
    return ~c;
}

inline uint32_t adler32(uint32_t adler, const uint8_t* p, size_t n) {
    uint32_t a = adler & 0xFFFFu, b = adler >> 16;
    while (n > 0u) {
        size_t part = n < 5552u ? n : 5552u; // as many as fit before b could overflow
        for (n -= part; part > 0u; --part) b += a += *p++;
        a %= 65521u, b %= 65521u;
    }
    return b << 16 | a;
}

} // namespace flate

#endif
