// The decoder of DEFLATE streams (RFC 1951) for rivr's tools, its VMs, krnl and programs on it
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_DEFLATE_INFLATE_H
#define LIB_DEFLATE_INFLATE_H

#include <stddef.h>
#include <stdint.h>

namespace flate {

// Takes bytes from a pointer, or from what has the same operator[]
template <class Source = const uint8_t*> struct BitReader {
    Source         src;
    size_t         len;
    size_t         pos;
    uint64_t       bitbuf;
    uint32_t       bitcnt;

    void fill() {
        while (bitcnt <= 56u && pos < len) {
            bitbuf |= static_cast<uint64_t>(src[pos++]) << bitcnt;
            bitcnt += 8u;
        }
    }

    bool read_bits(uint32_t n, uint32_t* out) {
        if (n == 0u) {
            *out = 0u;
            return true;
        }
        if (bitcnt < n) {
            fill();
            if (bitcnt < n) return false;
        }
        *out = static_cast<uint32_t>(bitbuf & ((1ULL << n) - 1ULL));
        bitbuf >>= n;
        bitcnt -= n;
        return true;
    }

    void align_byte() {
        const uint32_t drop = bitcnt & 7u;
        bitbuf >>= drop;
        bitcnt -= drop;
        const size_t whole = bitcnt >> 3;
        pos -= whole;
        bitbuf = 0u;
        bitcnt = 0u;
    }
};

struct Codes {
    static constexpr uint32_t kMaxBits  = 15u;
    static constexpr uint32_t kFastBits = 9u;
    static constexpr uint32_t kFastSize = 1u << kFastBits;
    static constexpr uint32_t kFastMask = kFastSize - 1u;
    uint16_t count[kMaxBits + 1u];
    uint16_t symbol[288];
    uint16_t fast_lut[kFastSize]; // (symbol << 4) | bit_len for 1..9 bit codes; 0 = 10..15 bit slow path

    bool build(const uint8_t* lengths, uint32_t num_syms) {
        if (num_syms > 288u) return false;
        for (uint32_t i = 0u; i <= kMaxBits; ++i) count[i] = 0u;
        for (uint32_t i = 0u; i < kFastSize; ++i) fast_lut[i] = 0u;
        for (uint32_t i = 0u; i < num_syms; ++i) {
            if (lengths[i] > kMaxBits) return false;
            if (lengths[i] != 0u) ++count[lengths[i]];
        }
        int32_t left = 1;
        for (uint32_t len = 1u; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= static_cast<int32_t>(count[len]);
            if (left < 0) return false;
        }
        uint16_t offs[kMaxBits + 1u];
        uint32_t next_code[kMaxBits + 1u];
        offs[1] = 0u;
        uint32_t code = 0u;
        for (uint32_t len = 1u; len <= kMaxBits; ++len) {
            if (len < kMaxBits) {
                offs[len + 1u] = static_cast<uint16_t>(offs[len] + count[len]);
            }
            code = (code + count[len - 1u]) << 1;
            next_code[len] = code;
        }
        for (uint32_t i = 0u; i < num_syms; ++i) {
            const uint32_t len = lengths[i];
            if (len != 0u) {
                symbol[offs[len]++] = static_cast<uint16_t>(i);
                if (len <= kFastBits) {
                    const uint32_t c = next_code[len]++;
                    uint32_t rev = 0u;
                    for (uint32_t b = 0u; b < len; ++b) {
                        rev = (rev << 1) | ((c >> b) & 1u);
                    }
                    const uint16_t entry = static_cast<uint16_t>((i << 4) | len);
                    const uint32_t step = 1u << len;
                    for (uint32_t idx = rev; idx < kFastSize; idx += step) {
                        fast_lut[idx] = entry;
                    }
                }
            }
        }
        return true;
    }

    template <class Source> bool decode(BitReader<Source>& br, uint16_t* out) const {
        if (br.bitcnt < kFastBits) br.fill();
        const uint16_t entry = fast_lut[br.bitbuf & kFastMask];
        const uint32_t fast_len = entry & 0x0Fu;
        if (fast_len != 0u && fast_len <= br.bitcnt) {
            br.bitbuf >>= fast_len;
            br.bitcnt -= fast_len;
            *out = static_cast<uint16_t>(entry >> 4);
            return true;
        }
        int32_t code = 0;
        int32_t first = 0;
        int32_t index = 0;
        for (uint32_t len = 1u; len <= kMaxBits; ++len) {
            uint32_t b = 0u;
            if (!br.read_bits(1u, &b)) return false;
            code |= static_cast<int32_t>(b);
            const int32_t cnt = static_cast<int32_t>(count[len]);
            if (code - cnt < first) {
                *out = symbol[index + (code - first)];
                return true;
            }
            index += cnt;
            first = (first + cnt) << 1;
            code <<= 1;
        }
        return false;
    }
};

template <class Source, class Sink> bool inflate_block(BitReader<Source>& br, const Codes& litlen, const Codes& dist, Sink& out) {
    static constexpr uint16_t kLenBase[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static constexpr uint8_t kLenExtra[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static constexpr uint16_t kDistBase[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
    };
    static constexpr uint8_t kDistExtra[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };

    for (;;) {
        uint16_t sym = 0u;
        if (!litlen.decode(br, &sym)) return false;
        if (sym < 256u) {
            if (!out.put(static_cast<uint8_t>(sym))) return false;
        } else if (sym == 256u) {
            return true;
        } else if (sym <= 285u) {
            const uint32_t li = sym - 257u;
            uint32_t extra = 0u;
            if (!br.read_bits(kLenExtra[li], &extra)) return false;
            const size_t length = static_cast<size_t>(kLenBase[li]) + extra;

            uint16_t dsym = 0u;
            if (!dist.decode(br, &dsym) || dsym >= 30u) return false;
            uint32_t dextra = 0u;
            if (!br.read_bits(kDistExtra[dsym], &dextra)) return false;
            const size_t distance = static_cast<size_t>(kDistBase[dsym]) + dextra;

            if (!out.repeat(distance, length)) return false;
        } else {
            return false;
        }
    }
}

// Gives false if the stream is damaged or `out` takes no more; `br` stands behind the stream after success
template <class Source, class Sink> bool inflate(BitReader<Source>& br, Sink& out) {
    uint32_t bfinal = 0u;
    do {
        uint32_t btype = 0u;
        if (!br.read_bits(1u, &bfinal) || !br.read_bits(2u, &btype)) return false;
        if (btype == 0u) {
            br.align_byte();
            if (br.pos + 4u > br.len) return false;
            const auto number = [&](size_t at) { return static_cast<uint16_t>(br.src[at] | br.src[at + 1u] << 8); };
            const uint16_t blen = number(br.pos), nlen = number(br.pos + 2u);
            br.pos += 4u;
            if (static_cast<uint16_t>(blen ^ 0xFFFFu) != nlen) return false;
            if (blen > br.len - br.pos) return false;
            for (size_t i = 0u; i < blen; ++i)
                if (!out.put(br.src[br.pos++])) return false;
        } else if (btype == 1u) {
            uint8_t ll_lens[288];
            uint8_t d_lens[30];
            for (uint32_t i = 0u; i <= 143u; ++i) ll_lens[i] = 8u;
            for (uint32_t i = 144u; i <= 255u; ++i) ll_lens[i] = 9u;
            for (uint32_t i = 256u; i <= 279u; ++i) ll_lens[i] = 7u;
            for (uint32_t i = 280u; i <= 287u; ++i) ll_lens[i] = 8u;
            for (uint32_t i = 0u; i < 30u; ++i) d_lens[i] = 5u;
            Codes litlen{}, dist{};
            if (!litlen.build(ll_lens, 288u) || !dist.build(d_lens, 30u)) return false;
            if (!inflate_block(br, litlen, dist, out)) return false;
        } else if (btype == 2u) {
            uint32_t hlit = 0u, hdist = 0u, hclen = 0u;
            if (!br.read_bits(5u, &hlit) || !br.read_bits(5u, &hdist) || !br.read_bits(4u, &hclen)) {
                return false;
            }
            hlit += 257u;
            hdist += 1u;
            hclen += 4u;
            if (hlit > 286u || hdist > 30u) return false;

            static constexpr uint8_t kOrder[19] = {
                16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
            };
            uint8_t cl_lens[19]{};
            for (uint32_t i = 0u; i < hclen; ++i) {
                uint32_t v = 0u;
                if (!br.read_bits(3u, &v)) return false;
                cl_lens[kOrder[i]] = static_cast<uint8_t>(v);
            }
            Codes cl_tbl{};
            if (!cl_tbl.build(cl_lens, 19u)) return false;

            uint8_t lens[286u + 30u]{};
            const uint32_t total = hlit + hdist;
            uint32_t idx = 0u;
            while (idx < total) {
                uint16_t sym = 0u;
                if (!cl_tbl.decode(br, &sym)) return false;
                if (sym < 16u) {
                    lens[idx++] = static_cast<uint8_t>(sym);
                } else {
                    uint8_t val = 0u;
                    uint32_t rep = 0u;
                    if (sym == 16u) {
                        if (idx == 0u) return false;
                        val = lens[idx - 1u];
                        if (!br.read_bits(2u, &rep)) return false;
                        rep += 3u;
                    } else if (sym == 17u) {
                        if (!br.read_bits(3u, &rep)) return false;
                        rep += 3u;
                    } else if (sym == 18u) {
                        if (!br.read_bits(7u, &rep)) return false;
                        rep += 11u;
                    } else {
                        return false;
                    }
                    if (idx + rep > total) return false;
                    for (uint32_t r = 0u; r < rep; ++r) lens[idx++] = val;
                }
            }
            Codes litlen{}, dist{};
            if (!litlen.build(lens, hlit) || !dist.build(lens + hlit, hdist)) return false;
            if (!inflate_block(br, litlen, dist, out)) return false;
        } else {
            return false;
        }
    } while (bfinal == 0u);
    return true;
}

// Writes into memory of a known size
struct Buffer {
    uint8_t* data;
    size_t   capacity, size = 0u;

    bool put(uint8_t byte) {
        if (size >= capacity) return false;
        data[size++] = byte;
        return true;
    }
    bool repeat(size_t distance, size_t length) {
        if (distance == 0u || distance > size || length > capacity - size) return false;
        for (; length > 0u; --length, ++size) data[size] = data[size - distance];
        return true;
    }
};

// Writes behind what a growing container (std::vector, std::string) holds
template <class Container> struct Appended {
    Container& data;

    bool put(uint8_t byte) {
        data.push_back(static_cast<typename Container::value_type>(byte));
        return true;
    }
    bool repeat(size_t distance, size_t length) {
        if (distance == 0u || distance > data.size()) return false;
        for (; length > 0u; --length) data.push_back(data[data.size() - distance]);
        return true;
    }
};

} // namespace flate

#endif
