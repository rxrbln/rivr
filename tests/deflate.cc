// Tests of lib/deflate, with streams of its own and fixed ones of zlib
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#include "examples/vm/vm_zlib.h"

#include <cstdio>
#include <string>

static int failed = 0;
#define CHECK(x) ((x) ? void() : (failed++, void(std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x))))

static std::vector<uint8_t> sample(size_t size, uint32_t kinds) {
  std::vector<uint8_t> out(size);
  uint32_t state = 1;
  for (uint8_t& byte : out) {
    state = state * 1103515245u + 12345u;
    byte = (uint8_t)((state >> 16) % kinds);
  }
  return out;
}

int main() {
  // By zlib: a stored block, one with the fixed codes and one with codes of its own
  const std::vector<uint8_t> stored = {0x01, 0x03, 0x00, 0xfc, 0xff, 'a', 'b', 'c'}, fixed = {0x4b, 0x4c, 0x84, 0x01, 0x00};
  const std::vector<uint8_t> own = {0xed, 0xcd, 0xc1, 0x11, 0xc0, 0x30, 0x08, 0x03, 0xc1, 0x5a, 0x0f, 0x2c, 0xe3, 0xfe, 0x2b, 0xc8, 0x79, 0x26, 0xbf, 0xb4, 0x90, 0x1f, 0xac, 0x18, 0x44, 0x91, 0xa2, 0xab, 0xc3, 0xa4, 0xc2, 0x9e, 0x51, 0xce, 0x80, 0x3e, 0xe8, 0xcb, 0x21, 0xa6, 0xe3, 0xaa, 0xdf, 0xfb, 0x69, 0x74, 0xe7, 0x64, 0xa3, 0x9b, 0xea, 0xe8, 0xa6, 0xcb, 0x55, 0x57, 0x26, 0x87, 0x7b, 0x8f, 0xde, 0xe8, 0xce, 0xfe, 0xb7, 0xe8, 0xfd, 0xf3, 0xf7, 0x7e, 0x7a, 0x1f};
  std::vector<uint8_t> out;
  CHECK(vmInflateRaw(stored.data(), stored.size(), out) && std::string(out.begin(), out.end()) == "abc");
  CHECK(vmInflateRaw(fixed.data(), fixed.size(), out) && std::string(out.begin(), out.end()) == "abcaaaaaaaaaa");
  out.clear();
  CHECK(vmInflateRaw(own.data(), own.size(), out) && out.size() == 400);
  for (size_t i = 0; i < out.size(); i++)
    CHECK(out[i] == "abcdefgh"[i % 5 ? (i * i * i + i / 3) % 8 : 0]);
  for (size_t n = 0; n < own.size(); n++) {
    out.clear();
    CHECK(!vmInflateRaw(own.data(), n, out));
  }

  for (const size_t size : {0u, 1u, 300u, 70000u})
    for (const uint32_t kinds : {1u, 3u, 256u}) {
      const std::vector<uint8_t> data = sample(size, kinds), packed = vmDeflateRaw(data.data(), data.size());
      out.clear();
      CHECK(vmInflateRaw(packed.data(), packed.size(), out) && out == data);
      // Into memory that is as large as the data, and one byte less
      std::vector<uint8_t> memory(size + 1);
      flate::BitReader<> bits{packed.data(), packed.size(), 0, 0, 0};
      flate::Buffer whole{memory.data(), size};
      CHECK(flate::inflate(bits, whole) && whole.size == size && std::equal(data.begin(), data.end(), memory.begin()));
      if (size) {
        bits = {packed.data(), packed.size(), 0, 0, 0};
        flate::Buffer less{memory.data(), size - 1};
        CHECK(!flate::inflate(bits, less) && less.size < size);
      }
    }

  // In parts of any size, with each wrapping
  {
    std::vector<uint8_t> data = sample(200000, 5);
    const std::vector<uint8_t> noise = sample(150000, 256);
    data.insert(data.end(), noise.begin(), noise.end());
    data.resize(900000, 'x');
    for (const flate::Wrap wrap : {flate::Wrap::None, flate::Wrap::Zlib, flate::Wrap::Gzip})
      for (const size_t most : {1u, 700u, 100000u, 1000000u}) {
        flate::Encoder encoder(wrap);
        std::vector<uint8_t> packed;
        uint32_t state = 1;
        for (size_t at = 0; at < data.size();) {
          state = state * 1103515245u + 12345u;
          const size_t n = std::min<size_t>(data.size() - at, 1 + (state >> 8) % most);
          encoder.write(data.data() + at, n, false, packed);
          at += n;
        }
        encoder.write(nullptr, 0, true, packed);
        out.clear();
        CHECK(wrap == flate::Wrap::None   ? vmInflateRaw(packed.data(), packed.size(), out)
              : wrap == flate::Wrap::Zlib ? vmZlibDecompress(packed.data(), packed.size(), out)
                                          : vmGzipDecompress(packed.data(), packed.size(), out));
        CHECK(out == data && packed.size() < 223000);
      }
  }

  // Codes that Huffman would make longer than what the format has: the counts are Fibonacci numbers
  for (const uint32_t most : {7u, 15u}) {
    uint32_t count[19] = {1, 1};
    uint8_t lens[19];
    for (uint32_t i = 2; i < 19; i++)
      count[i] = count[i - 1] + count[i - 2];
    flate::code_lengths(count, 19, most, lens);
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 19; i++) {
      CHECK(lens[i] >= 1 && lens[i] <= most && (i == 0 || lens[i] <= lens[i - 1]));
      sum += 1u << (most - lens[i]);
    }
    CHECK(sum == 1u << most);
  }

  const uint8_t* const digits = reinterpret_cast<const uint8_t*>("123456789");
  CHECK(flate::crc32(0, digits, 9) == 0xCBF43926u && flate::crc32(flate::crc32(0, digits, 4), digits + 4, 5) == 0xCBF43926u);
  CHECK(flate::adler32(1, digits, 9) == 0x091E01DEu && flate::adler32(flate::adler32(1, digits, 4), digits + 4, 5) == 0x091E01DEu);

  // Cut and damaged streams end, without an access outside of them (run with the sanitizers)
  const std::vector<uint8_t> data = sample(5000, 7), packed = vmDeflateRaw(data.data(), data.size());
  for (size_t n = 0; n < packed.size(); n++) {
    const std::vector<uint8_t> cut(packed.begin(), packed.begin() + (std::ptrdiff_t)n);
    out.clear();
    CHECK(!vmInflateRaw(cut.data(), cut.size(), out));
    std::vector<uint8_t> other = packed, memory(data.size());
    other[n] ^= (uint8_t)(1u << (n % 8));
    flate::BitReader<> bits{other.data(), other.size(), 0, 0, 0};
    flate::Buffer to{memory.data(), memory.size()};
    (void)flate::inflate(bits, to);
    CHECK(to.size <= memory.size());
  }
  std::printf("deflate: %d failed\n", failed);
  return failed != 0;
}
