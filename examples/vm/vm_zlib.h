// rivr - shared RFC 1950 / 1951 / 1952 DEFLATE, zlib, gzip, CRC32, and Adler-32
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include "comp/util.h"
#include "lib/deflate/deflate.h"
#include "lib/deflate/inflate.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

inline std::vector<uint8_t> vmDeflate(const uint8_t* in, size_t len, flate::Wrap wrap) {
  std::vector<uint8_t> out;
  flate::Encoder(wrap).write(in, len, true, out);
  return out;
}

inline std::vector<uint8_t> vmDeflateRaw(const uint8_t* in, size_t len) { return vmDeflate(in, len, flate::Wrap::None); }
inline std::vector<uint8_t> vmZlibCompress(const uint8_t* in, size_t len) { return vmDeflate(in, len, flate::Wrap::Zlib); }
inline std::vector<uint8_t> vmGzipCompress(const uint8_t* in, size_t len) { return vmDeflate(in, len, flate::Wrap::Gzip); }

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
  if (flate::adler32(1, out.data(), out.size()) != want)
    return fail("zlib Adler-32 checksum mismatch");
  return true;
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
  if (flate::crc32(0, out.data(), out.size()) != wantCrc || (uint32_t)(out.size() & 0xffffffffu) != wantSize)
    return fail("gzip CRC32/size mismatch");
  return true;
}
