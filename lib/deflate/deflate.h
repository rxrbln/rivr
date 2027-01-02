// The encoder of DEFLATE streams (RFC 1951), bare or as zlib (RFC 1950) and gzip (RFC 1952), for data that comes in parts
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_DEFLATE_DEFLATE_H
#define LIB_DEFLATE_DEFLATE_H

#include "checksum.h"
#include "symbols.h"

#include <algorithm>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <vector>

namespace flate {

enum class Wrap : uint8_t { None, Zlib, Gzip };

// Lengths of at most `most` bits for `n` symbols that occur `count` times; all others get none.
// The sum of 2^-length is 1, but for a single symbol, which has one bit.
inline void code_lengths(const uint32_t* count, uint32_t n, uint32_t most, uint8_t* lens) {
    struct Leaf {
        uint32_t count, symbol;
    };
    Leaf leaf[288];
    uint32_t used = 0u;
    for (uint32_t i = 0u; i < n; ++i) {
        lens[i] = 0u;
        if (count[i] != 0u) leaf[used++] = {count[i], i};
    }
    if (used < 2u) {
        if (used == 1u) lens[leaf[0].symbol] = 1u;
        return;
    }
    std::sort(leaf, leaf + used, [](const Leaf& a, const Leaf& b) { return a.count != b.count ? a.count < b.count : a.symbol < b.symbol; });
    // Huffman with two queues: the leaves and the inner nodes, which come in the order of their weight
    uint64_t weight[288];
    uint32_t parent[2u * 288u], leaves = 0u, inner = 0u;
    for (uint32_t made = 0u; made + 1u < used; ++made) {
        uint64_t sum = 0u;
        for (int k = 0; k < 2; ++k) {
            if (leaves < used && (inner >= made || leaf[leaves].count <= weight[inner])) {
                sum += leaf[leaves].count;
                parent[leaves++] = used + made;
            } else {
                sum += weight[inner];
                parent[used + inner++] = used + made;
            }
        }
        weight[made] = sum;
    }
    uint32_t of_length[289] = {}, depth[2u * 288u];
    const uint32_t root = 2u * used - 2u;
    depth[root] = 0u;
    for (uint32_t i = root; i-- > 0u;) {
        depth[i] = depth[parent[i]] + 1u;
        if (i < used) ++of_length[depth[i] < most ? depth[i] : most];
    }
    // Codes that were cut to `most` take more than there is: shorter ones make room, as few as possible
    uint64_t taken = 0u;
    for (uint32_t i = 1u; i <= most; ++i) taken += uint64_t{of_length[i]} << (most - i);
    for (; taken > uint64_t{1} << most; --taken) {
        --of_length[most];
        for (uint32_t i = most - 1u; i > 0u; --i) {
            if (of_length[i] == 0u) continue;
            --of_length[i];
            of_length[i + 1u] += 2u;
            break;
        }
    }
    for (uint32_t i = 0u, len = most; i < used; ++i) { // the rarest first
        while (of_length[len] == 0u) --len;
        --of_length[len];
        lens[leaf[i].symbol] = static_cast<uint8_t>(len);
    }
}

// The bits of canonical codes, in the order in which they are sent
inline void code_bits(const uint8_t* lens, uint32_t n, uint16_t* bits) {
    uint32_t count[17] = {}, next[17] = {};
    for (uint32_t i = 0u; i < n; ++i) ++count[lens[i]];
    count[0] = 0u;
    for (uint32_t i = 1u; i < 17u; ++i) next[i] = (next[i - 1u] + count[i - 1u]) << 1;
    for (uint32_t i = 0u; i < n; ++i) {
        uint32_t code = lens[i] ? next[lens[i]]++ : 0u, turned = 0u;
        for (uint32_t k = 0u; k < lens[i]; ++k, code >>= 1) turned = turned << 1 | (code & 1u);
        bits[i] = static_cast<uint16_t>(turned);
    }
}

class Encoder {
public:
    explicit Encoder(Wrap wrap = Wrap::None) : _wrap(wrap), _sum(wrap == Wrap::Zlib ? 1u : 0u), _head(kHashes), _before(kWindow) {}

    // Compresses n bytes more and adds to `out` (std::vector<uint8_t>) what is through; the last call ends the stream
    template <class Bytes> void write(const uint8_t* data, size_t n, bool last, Bytes& out) {
        if (_wrap == Wrap::Zlib) _sum = adler32(_sum, data, n);
        else if (_wrap == Wrap::Gzip) _sum = crc32(_sum, data, n);
        _size += n;
        if (!_started) start(out);
        do {
            const size_t part = std::min(n, kStretch);
            _in.insert(_in.end(), data, data + part);
            data += part, n -= part;
            scan(last && n == 0u, out);
        } while (n > 0u);
        if (last) end(out);
    }

private:
    static constexpr uint32_t kWindow = 1u << 15, kHashBits = 15u, kHashes = 1u << kHashBits;
    static constexpr uint32_t kShortest = 3u, kLongest = 258u;
    static constexpr uint32_t kGood = 8u, kNice = 128u, kSteps = 128u; // as level 6 of zlib does
    static constexpr size_t   kStretch = 1u << 16; // of input that one turn takes, far below 2^32
    static constexpr size_t   kBlock = 1u << 17;   // of input in a block, at most
    static constexpr size_t   kTokens = 1u << 15;

    struct Match {
        uint32_t length = 0u, distance = 0u;
    };

    static uint32_t length_code(uint32_t length) {
        if (length < 11u) return length - 3u;
        if (length == kLongest) return 28u;
        const uint32_t top = 31u - static_cast<uint32_t>(__builtin_clz(length - 3u));
        return 4u * (top - 1u) + ((length - 3u) >> (top - 2u) & 3u);
    }
    static uint32_t distance_code(uint32_t distance) {
        if (distance < 5u) return distance - 1u;
        const uint32_t top = 31u - static_cast<uint32_t>(__builtin_clz(distance - 1u));
        return 2u * top + ((distance - 1u) >> (top - 1u) & 1u);
    }

    template <class Bytes> void put(uint32_t value, uint32_t n, Bytes& out) { // n <= 32
        _bits |= uint64_t{value} << _count;
        for (_count += n; _count >= 8u; _count -= 8u, _bits >>= 8) out.push_back(static_cast<uint8_t>(_bits));
    }
    template <class Bytes> void align(Bytes& out) {
        if (_count > 0u) put(0u, 8u - _count, out);
    }
    template <class Bytes> void start(Bytes& out) {
        _started = true;
        static constexpr uint8_t kZlib[2] = {0x78, 0x9C}, kGzip[10] = {0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 3};
        if (_wrap == Wrap::Zlib) out.insert(out.end(), kZlib, kZlib + 2);
        else if (_wrap == Wrap::Gzip) out.insert(out.end(), kGzip, kGzip + 10);
    }
    template <class Bytes> void end(Bytes& out) {
        align(out);
        for (uint32_t i = 0u; _wrap != Wrap::None && i < 4u; ++i) put(_sum >> (_wrap == Wrap::Zlib ? 24u - 8u * i : 8u * i) & 0xFFu, 8u, out);
        if (_wrap == Wrap::Gzip) put(static_cast<uint32_t>(_size), 32u, out);
    }

    // Places are counted from the start of the stream, modulo 2^32; those of new tables (0) are too far away.
    // Each match is compared byte by byte, so an old place can give no wrong one.
    uint32_t place(size_t at) const { return _base + static_cast<uint32_t>(at); }
    uint32_t hash(size_t at) const {
        const uint8_t* p = _in.data() + at;
        return ((p[0] | uint32_t{p[1]} << 8 | uint32_t{p[2]} << 16) * 0x9E3779B1u) >> (32u - kHashBits);
    }
    void enter(size_t at) {
        if (_in.size() - at < kShortest) return;
        uint32_t& first = _head[hash(at)];
        _before[place(at) % kWindow] = first;
        first = place(at);
    }
    // The longest match that is longer than `than`; enters the place as well
    Match find(size_t at, uint32_t than) {
        Match best{than, 0u};
        const size_t left = _in.size() - at;
        if (left < kShortest) return {};
        const uint8_t* const p = _in.data() + at;
        const uint32_t most = static_cast<uint32_t>(std::min<size_t>(left, kLongest)), here = place(at);
        uint32_t from = _head[hash(at)];
        enter(at);
        if (than >= most) return {};
        for (uint32_t steps = than >= kGood ? kSteps / 4u : kSteps, last = 0u; steps > 0u; --steps) {
            const uint32_t distance = here - from;
            if (distance <= last || distance > kWindow || distance > at) break;
            last = distance;
            const uint8_t* const q = p - distance;
            if (q[best.length] == p[best.length] && q[0] == p[0] && q[1] == p[1]) {
                const uint32_t n = same(p, q, most);
                if (n > best.length) {
                    best = {n, distance};
                    if (n >= kNice || n == most) break;
                }
            }
            from = _before[from % kWindow];
        }
        // Three bytes from far away need more bits than they have as literals
        if (best.distance == 0u || best.length < kShortest || (best.length == kShortest && best.distance > 4096u)) return {};
        return best;
    }
    static uint32_t same(const uint8_t* p, const uint8_t* q, uint32_t most) {
        uint32_t n = 0u;
        for (; n + 8u <= most; n += 8u) {
            uint64_t a, b;
            memcpy(&a, p + n, 8u), memcpy(&b, q + n, 8u);
            if (a != b) break;
        }
        while (n < most && p[n] == q[n]) ++n;
        return n;
    }

    void literal(uint8_t byte) {
        _tokens.push_back(byte);
        ++_literals[byte];
    }
    void repeat(const Match& m) {
        _tokens.push_back(m.length << 16 | m.distance);
        ++_literals[257u + length_code(m.length)];
        ++_distances[distance_code(m.distance)];
    }

    // Goes on as far as the next match and the one behind it can be as long as possible; to the end if there comes no more
    template <class Bytes> void scan(bool last, Bytes& out) {
        for (;;) {
            const size_t left = _in.size() - _at;
            if (left == 0u || (!last && left < kLongest + 1u + kShortest)) break;
            const Match m = _known ? _next : find(_at, 0u);
            _known = false;
            if (m.length == 0u) {
                literal(_in[_at++]);
            } else {
                // A longer one that starts a byte later is better
                if (m.length < kNice && left > 1u) {
                    _next = find(_at + 1u, m.length);
                    _known = true;
                }
                if (_known && _next.length > m.length) {
                    literal(_in[_at++]);
                } else {
                    repeat(m);
                    for (uint32_t i = _known ? 2u : 1u; i < m.length; ++i) enter(_at + i);
                    _known = false;
                    _at += m.length;
                }
            }
            if (_tokens.size() >= kTokens || _at - _block >= kBlock) block(false, out);
        }
        if (last) block(true, out);
    }

    template <class Bytes> void block(bool last, Bytes& out) {
        ++_literals[256];
        uint8_t lens[288u + 30u], fixed[288u + 30u];
        uint16_t codes[288u + 30u];
        for (uint32_t i = 0u; i < 288u; ++i) fixed[i] = i < 144u ? 8u : i < 256u ? 9u : i < 280u ? 7u : 8u;
        memset(fixed + 288u, 5, 30u);
        // Two codes at least: some decoders refuse a table with less
        uint32_t distances[30], any = 0u;
        for (uint32_t i = 0u; i < 30u; ++i) any += (distances[i] = _distances[i]) != 0u;
        for (uint32_t i = 0u; any < 2u; ++i)
            if (distances[i] == 0u) distances[i] = 1u, ++any;
        code_lengths(_literals, 286u, 15u, lens);
        code_lengths(distances, 30u, 15u, lens + 288u);

        uint32_t n = 286u, d = 30u;
        while (n > 257u && lens[n - 1u] == 0u) --n;
        while (d > 1u && lens[288u + d - 1u] == 0u) --d;
        uint8_t all[286u + 30u];
        memcpy(all, lens, n);
        memcpy(all + n, lens + 288u, d);
        // Runs as the codes 16 to 18: the code, and behind it the value of its extra bits
        uint8_t runs[286u + 30u], extra[286u + 30u], run_lens[19];
        uint32_t used = 0u, run_count[19] = {};
        for (uint32_t i = 0u; i < n + d;) {
            uint32_t k = 1u;
            while (i + k < n + d && all[i + k] == all[i]) ++k;
            const auto add = [&](uint32_t code, uint32_t value) {
                runs[used] = static_cast<uint8_t>(code), extra[used++] = static_cast<uint8_t>(value);
                ++run_count[code];
            };
            const uint32_t value = all[i];
            i += k;
            if (value != 0u) add(value, 0u), --k;
            while (k >= 3u) {
                const uint32_t part = std::min(k, value != 0u ? 6u : 138u);
                if (value != 0u) add(16u, part - 3u);
                else if (part < 11u) add(17u, part - 3u);
                else add(18u, part - 11u);
                k -= part;
            }
            for (; k > 0u; --k) add(value, 0u);
        }
        code_lengths(run_count, 19u, 7u, run_lens);
        uint32_t sent = 19u;
        while (sent > 4u && run_lens[kLengthOrder[sent - 1u]] == 0u) --sent;

        uint64_t own = 14u + 3u * sent, usual = 0u;
        for (uint32_t i = 0u; i < 19u; ++i) own += uint64_t{run_count[i]} * (run_lens[i] + (i < 16u ? 0u : i == 16u ? 2u : i == 17u ? 3u : 7u));
        for (uint32_t i = 0u; i < 286u; ++i) {
            const uint32_t more = i < 257u ? 0u : kLenExtra[i - 257u];
            own += uint64_t{_literals[i]} * (lens[i] + more), usual += uint64_t{_literals[i]} * (fixed[i] + more);
        }
        for (uint32_t i = 0u; i < 30u; ++i)
            own += uint64_t{_distances[i]} * (lens[288u + i] + kDistExtra[i]), usual += uint64_t{_distances[i]} * (5u + kDistExtra[i]);

        const size_t size = _at - _block;
        const uint64_t plain = (uint64_t{size} + 4u * (size / 65535u + 1u)) * 8u + 3u * (size / 65535u) + 7u;
        if (plain < std::min(own, usual)) {
            size_t from = _block;
            do {
                const size_t part = std::min<size_t>(_at - from, 65535u);
                put(last && from + part == _at, 3u, out);
                align(out);
                put(static_cast<uint32_t>(part | (~part & 0xFFFFu) << 16), 32u, out);
                out.insert(out.end(), _in.begin() + static_cast<ptrdiff_t>(from), _in.begin() + static_cast<ptrdiff_t>(from + part));
                from += part;
            } while (from < _at);
        } else {
            const bool tables = own < usual;
            put((last ? 1u : 0u) | (tables ? 2u : 1u) << 1, 3u, out);
            if (tables) {
                put((n - 257u) | (d - 1u) << 5 | (sent - 4u) << 10, 14u, out);
                for (uint32_t i = 0u; i < sent; ++i) put(run_lens[kLengthOrder[i]], 3u, out);
                code_bits(run_lens, 19u, codes);
                for (uint32_t i = 0u; i < used; ++i) {
                    put(codes[runs[i]], run_lens[runs[i]], out);
                    if (runs[i] >= 16u) put(extra[i], runs[i] == 16u ? 2u : runs[i] == 17u ? 3u : 7u, out);
                }
            }
            const uint8_t* const use = tables ? lens : fixed;
            code_bits(use, tables ? 286u : 288u, codes);
            code_bits(use + 288u, 30u, codes + 288u);
            for (const uint32_t t : _tokens) {
                const uint32_t length = t >> 16, distance = t & 0xFFFFu;
                if (length == 0u) {
                    put(codes[t], use[t], out);
                    continue;
                }
                const uint32_t l = length_code(length), far = distance_code(distance);
                put(codes[257u + l] | (length - kLenBase[l]) << use[257u + l], use[257u + l] + kLenExtra[l], out);
                put(codes[288u + far] | (distance - kDistBase[far]) << use[288u + far], use[288u + far] + kDistExtra[far], out);
            }
            put(codes[256], use[256], out);
        }
        _tokens.clear();
        memset(_literals, 0, sizeof _literals);
        memset(_distances, 0, sizeof _distances);
        // Matches reach back over one window
        if (const size_t gone = _at > 4u * kWindow ? _at - kWindow : 0u; gone > 0u) {
            _in.erase(_in.begin(), _in.begin() + static_cast<ptrdiff_t>(gone));
            _base += static_cast<uint32_t>(gone);
            _at = kWindow;
        }
        _block = _at;
    }

    Wrap                  _wrap;
    bool                  _started = false;
    uint32_t              _sum;
    uint64_t              _size = 0u;
    std::vector<uint8_t>  _in;       // the window, and what is not compressed yet
    size_t                _at = 0u;  // in _in: what is next, and where the block started
    size_t                _block = 0u;
    uint32_t              _base = kWindow + 1u;
    std::vector<uint32_t> _head, _before; // by hash: the last place, and by place: the one before
    std::vector<uint32_t> _tokens;        // a byte, or length << 16 | distance
    uint32_t              _literals[288] = {}, _distances[30] = {};
    Match                 _next;
    bool                  _known = false; // whether _next is that of _at
    uint64_t              _bits = 0u;
    uint32_t              _count = 0u;
};

} // namespace flate

#endif
