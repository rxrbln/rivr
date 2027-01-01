// Tests of lib/deflate/inflate.h, with the streams of the VMs' compressor and with fixed ones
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
