// rivr - shared RFC 1950 / 1951 / 1952 DEFLATE, zlib, gzip, CRC32, and Adler-32
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "comp/util.h"
#include "lib/deflate/inflate.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

struct VmCrc32Table {
  uint32_t v[256] = {};
  constexpr VmCrc32Table() {
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++)
        c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
      v[i] = c;
    }
  }
};
inline constexpr VmCrc32Table kVmCrc32Table;

inline uint32_t vmCrc32Update(uint32_t crc, const uint8_t* data, size_t len) {
  uint32_t c = crc ^ 0xFFFFFFFFu;
  for (size_t i = 0; i < len; i++)
    c = kVmCrc32Table.v[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
  return c ^ 0xFFFFFFFFu;
}

inline uint32_t vmAdler32Update(uint32_t adler, const uint8_t* data, size_t len) {
  uint32_t s1 = adler & 0xFFFFu, s2 = (adler >> 16) & 0xFFFFu;
  for (size_t i = 0; i < len; i++) {
    s1 = (s1 + data[i]) % 65521u;
    s2 = (s2 + s1) % 65521u;
  }
  return (s2 << 16) | s1;
}

inline constexpr uint16_t kVmDeflLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27,
                                                31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
inline constexpr uint8_t kVmDeflLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
inline constexpr uint16_t kVmDeflDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25,
                                                 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                                                 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
inline constexpr uint8_t kVmDeflDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                                 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

struct VmDeflBitWriter {
  std::vector<uint8_t> out;
  uint32_t bits = 0;
  int nbits = 0;
  void put(uint32_t v, int n) {
    bits |= (v << nbits);
    nbits += n;
    while (nbits >= 8) {
      out.push_back((uint8_t)(bits & 0xFFu));
      bits >>= 8;
      nbits -= 8;
    }
  }
  void putRev(uint32_t v, int n) {
    uint32_t r = 0;
    for (int i = 0; i < n; i++)
      r = (r << 1) | ((v >> i) & 1u);
    put(r, n);
  }
  void putLit(uint32_t sym) {
    if (sym <= 143)
      putRev(48u + sym, 8);
    else if (sym <= 255)
      putRev(400u + (sym - 144u), 9);
    else if (sym <= 279)
      putRev(sym - 256u, 7);
    else
      putRev(192u + (sym - 280u), 8);
  }
  void flush() {
    if (nbits > 0) {
      out.push_back((uint8_t)(bits & 0xFFu));
      bits = 0;
      nbits = 0;
    }
  }
};

// RFC 1951 raw DEFLATE (LZ77 hash-chain + fixed Huffman, stored fallback for incompressible inputs).
inline std::vector<uint8_t> vmDeflateRaw(const uint8_t* in, size_t len) {
  auto makeStored = [&]() {
    std::vector<uint8_t> out;
    size_t pos = 0;
    do {
      size_t blk = std::min<size_t>(len - pos, 65535);
      bool last = (pos + blk >= len);
      out.push_back(last ? 1 : 0);
      uint16_t l = (uint16_t)blk, nl = (uint16_t)~l;
      out.push_back((uint8_t)(l & 0xFF));
      out.push_back((uint8_t)(l >> 8));
      out.push_back((uint8_t)(nl & 0xFF));
      out.push_back((uint8_t)(nl >> 8));
      if (blk)
        out.insert(out.end(), in + pos, in + pos + blk);
      pos += blk;
    } while (pos < len);
    return out;
  };
  if (len == 0)
    return makeStored();

  VmDeflBitWriter bw;
  bw.out.reserve(len / 2 + 16);
  bw.put(1, 1);  // BFINAL=1
  bw.put(1, 2);  // BTYPE=01 (fixed Huffman)

  static constexpr uint32_t kHashSize = 1u << 15;
  static constexpr uint32_t kWinSize = 32768u;
  static constexpr uint32_t kWinMask = kWinSize - 1u;
  std::vector<int32_t> head(kHashSize, -1);
  std::vector<int32_t> prev(kWinSize, -1);
  auto hash3 = [&](size_t p) -> uint32_t {
    return (((uint32_t)in[p] << 10) ^ ((uint32_t)in[p + 1] << 5) ^ (uint32_t)in[p + 2]) & (kHashSize - 1);
  };

  size_t i = 0;
  while (i < len) {
    size_t bestLen = 0, bestDist = 0;
    if (i + 3 <= len) {
      uint32_t h = hash3(i);
      int32_t cand = head[h];
      prev[i & kWinMask] = cand;
      head[h] = (int32_t)i;
      int steps = 0;
      while (cand >= 0 && (size_t)((int64_t)i - cand) <= kWinSize && steps++ < 64) {
        size_t dist = i - (size_t)cand;
        size_t maxL = std::min<size_t>(258, len - i);
        if (in[(size_t)cand] == in[i] && in[(size_t)cand + 1] == in[i + 1] && in[(size_t)cand + 2] == in[i + 2]) {
          size_t m = 3;
          while (m < maxL && in[(size_t)cand + m] == in[i + m])
            m++;
          if (m > bestLen) {
            bestLen = m;
            bestDist = dist;
            if (m == maxL)
              break;
          }
        }
        int32_t nxt = prev[(size_t)cand & kWinMask];
        if (nxt >= cand)
          break;
        cand = nxt;
      }
    }
    if (bestLen >= 3) {
      uint32_t lc = 0;
      while (lc + 1 < countof(kVmDeflLenBase) && bestLen >= kVmDeflLenBase[lc + 1])
        lc++;
      bw.putLit(257u + lc);
      if (kVmDeflLenExtra[lc])
        bw.put((uint32_t)(bestLen - kVmDeflLenBase[lc]), kVmDeflLenExtra[lc]);
      uint32_t dc = 0;
      while (dc + 1 < countof(kVmDeflDistBase) && bestDist >= kVmDeflDistBase[dc + 1])
        dc++;
      bw.putRev(dc, 5);
      if (kVmDeflDistExtra[dc])
        bw.put((uint32_t)(bestDist - kVmDeflDistBase[dc]), kVmDeflDistExtra[dc]);
      for (size_t k = 1; k < bestLen; k++) {
        if (i + k + 3 <= len) {
          uint32_t h = hash3(i + k);
          prev[(i + k) & kWinMask] = head[h];
          head[h] = (int32_t)(i + k);
        }
      }
      i += bestLen;
    } else {
      bw.putLit(in[i]);
      i++;
    }
  }
  bw.putLit(256);
  bw.flush();
  if (bw.out.size() > len + 10)
    return makeStored();
  return bw.out;
}

// RFC 1951 raw INFLATE; appends to `out`
inline bool vmInflateRaw(const uint8_t* in, size_t len, std::vector<uint8_t>& out, std::string* errOut = nullptr,
                         size_t expectLen = 0) {
  if (expectLen)
    out.reserve(out.size() + expectLen);
  flate::BitReader<> bits{in, len, 0, 0, 0};
  flate::Appended<std::vector<uint8_t>> sink{out};
  if (flate::inflate(bits, sink))
    return true;
  if (errOut)
    *errOut = bits.pos >= len && bits.bitcnt < 8 ? "unexpected end of DEFLATE stream" : "invalid DEFLATE stream";
  return false;
}

inline std::vector<uint8_t> vmZlibCompress(const uint8_t* in, size_t len) {
  auto raw = vmDeflateRaw(in, len);
  uint32_t ad = vmAdler32Update(1, in, len);
  std::vector<uint8_t> out;
  out.reserve(raw.size() + 6);
  out.push_back(0x78);
  out.push_back(0x9c);
  out.insert(out.end(), raw.begin(), raw.end());
  out.push_back((uint8_t)((ad >> 24) & 0xff));
  out.push_back((uint8_t)((ad >> 16) & 0xff));
  out.push_back((uint8_t)((ad >> 8) & 0xff));
  out.push_back((uint8_t)(ad & 0xff));
  return out;
}

inline bool vmZlibDecompress(const uint8_t* in, size_t len, std::vector<uint8_t>& out, std::string* errOut = nullptr) {
  auto fail = [&](const char* msg) {
    if (errOut)
      *errOut = msg;
    return false;
  };
  if (len < 6)
    return fail("truncated zlib stream");
  uint8_t cmf = in[0], flg = in[1];
  if ((cmf & 0x0f) != 8 || (((uint32_t)cmf * 256u + flg) % 31u) != 0)
    return fail("invalid zlib header");
  size_t off = 2;
  if (flg & 0x20) {
    if (len < 10)
      return fail("truncated zlib preset dict");
    off += 4;
  }
  if (!vmInflateRaw(in + off, len - off - 4, out, errOut))
    return false;
  uint32_t want = ((uint32_t)in[len - 4] << 24) | ((uint32_t)in[len - 3] << 16) | ((uint32_t)in[len - 2] << 8) |
                  (uint32_t)in[len - 1];
  if (vmAdler32Update(1, out.data(), out.size()) != want)
    return fail("zlib Adler-32 checksum mismatch");
  return true;
}

inline std::vector<uint8_t> vmGzipCompress(const uint8_t* in, size_t len) {
  auto raw = vmDeflateRaw(in, len);
  uint32_t crc = vmCrc32Update(0, in, len);
  std::vector<uint8_t> out;
  out.reserve(raw.size() + 18);
  static constexpr uint8_t kHdr[10] = {0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 3};
  out.insert(out.end(), kHdr, kHdr + countof(kHdr));
  out.insert(out.end(), raw.begin(), raw.end());
  for (int i = 0; i < 4; i++)
    out.push_back((uint8_t)((crc >> (i * 8)) & 0xff));
  uint32_t isz = (uint32_t)(len & 0xffffffffu);
  for (int i = 0; i < 4; i++)
    out.push_back((uint8_t)((isz >> (i * 8)) & 0xff));
  return out;
}

inline bool vmGzipDecompress(const uint8_t* in, size_t len, std::vector<uint8_t>& out, std::string* errOut = nullptr) {
  auto fail = [&](const char* msg) {
    if (errOut)
      *errOut = msg;
    return false;
  };
  if (len < 18 || in[0] != 0x1f || in[1] != 0x8b || in[2] != 8)
    return fail("invalid gzip header");
  uint8_t flg = in[3];
  size_t pos = 10;
  if (flg & 0x04) {
    if (pos + 2 > len)
      return fail("truncated gzip FEXTRA");
    uint16_t xlen = (uint16_t)(in[pos] | (in[pos + 1] << 8));
    pos += 2 + xlen;
  }
  if (flg & 0x08) {
    while (pos < len && in[pos] != 0)
      pos++;
    pos++;
  }
  if (flg & 0x10) {
    while (pos < len && in[pos] != 0)
      pos++;
    pos++;
  }
  if (flg & 0x02)
    pos += 2;
  if (pos + 8 > len)
    return fail("truncated gzip stream");
  if (!vmInflateRaw(in + pos, len - pos - 8, out, errOut))
    return false;
  uint32_t wantCrc = (uint32_t)in[len - 8] | ((uint32_t)in[len - 7] << 8) | ((uint32_t)in[len - 6] << 16) |
                     ((uint32_t)in[len - 5] << 24);
  uint32_t wantSize = (uint32_t)in[len - 4] | ((uint32_t)in[len - 3] << 8) | ((uint32_t)in[len - 2] << 16) |
                      ((uint32_t)in[len - 1] << 24);
  if (vmCrc32Update(0, out.data(), out.size()) != wantCrc || (uint32_t)(out.size() & 0xffffffffu) != wantSize)
    return fail("gzip CRC32/size mismatch");
  return true;
}
