// rivr - test harness: a static ELF64 PA-RISC executable (hppa64, wide mode
// code) as an ELF32 one with the same segments, for qemu-hppa's PA 2.0 CPUs,
// which run ELF32 in narrow mode only. The code then runs with 32-bit
// effective addresses: it checks the PA 2.0 instructions, the calling
// convention and frames, not wide addressing or the 64-bit kernel ABI.
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <cstdio>
#include <cstdint>
#include <vector>

static uint64_t get(const std::vector<uint8_t>& b, size_t at, int n) {
  uint64_t v = 0;
  for (int k = 0; k < n; k++)
    v = v << 8 | b[at + k];
  return v;
}
static void put(std::vector<uint8_t>& b, size_t at, uint64_t v, int n) {
  for (int k = n - 1; k >= 0; k--, v >>= 8)
    b[at + k] = (uint8_t)v;
}

int main(int argc, char** argv) {
  if (argc != 3) {
    fprintf(stderr, "usage: narrow ELF64-IN ELF32-OUT\n");
    return 2;
  }
  FILE* f = fopen(argv[1], "rb");
  if (!f) {
    perror(argv[1]);
    return 1;
  }
  std::vector<uint8_t> b;
  for (int c; (c = fgetc(f)) != EOF;)
    b.push_back((uint8_t)c);
  fclose(f);
  if (b.size() < 64 || b[0] != 0x7f || b[4] != 2 || b[5] != 2 || get(b, 18, 2) != 15 || get(b, 16, 2) != 2) {
    fprintf(stderr, "%s: no big-endian ELF64 PA-RISC executable\n", argv[1]);
    return 1;
  }
  uint64_t entry = get(b, 24, 8), phoff = get(b, 32, 8);
  unsigned phnum = (unsigned)get(b, 56, 2), phent = (unsigned)get(b, 54, 2);
  struct Ph {
    uint32_t type, flags;
    uint64_t off, va, filesz, memsz, align;
  };
  std::vector<Ph> ph;
  for (unsigned k = 0; k < phnum; k++) {
    size_t p = phoff + (size_t)k * phent;
    Ph h{(uint32_t)get(b, p, 4), (uint32_t)get(b, p + 4, 4), get(b, p + 8, 8), get(b, p + 16, 8),
         get(b, p + 32, 8), get(b, p + 40, 8), get(b, p + 48, 8)};
    if (h.va + h.memsz > 0x100000000ull || h.off + h.filesz > 0x100000000ull) {
      fprintf(stderr, "%s: segment beyond 4 GB\n", argv[1]);
      return 1;
    }
    ph.push_back(h);
  }
  // the ELF32 header and program headers over the ELF64 ones, no sections
  for (size_t k = 0; k < 64 + 56 * ph.size(); k++)
    b[k] = 0;
  const uint8_t ident[8] = {0x7f, 'E', 'L', 'F', 1, 2, 1, 3};
  for (int k = 0; k < 8; k++)
    b[k] = ident[k];
  put(b, 16, 2, 2);   // ET_EXEC
  put(b, 18, 15, 2);  // EM_PARISC
  put(b, 20, 1, 4);
  put(b, 24, entry, 4);
  put(b, 28, 52, 4);      // phoff
  put(b, 36, 0x0214, 4);  // EFA_PARISC_2_0, narrow
  put(b, 40, 52, 2);
  put(b, 42, 32, 2);
  put(b, 44, ph.size(), 2);
  put(b, 46, 40, 2);
  for (size_t k = 0; k < ph.size(); k++) {
    size_t p = 52 + 32 * k;
    put(b, p, ph[k].type, 4);
    put(b, p + 4, ph[k].off, 4);
    put(b, p + 8, ph[k].va, 4);
    put(b, p + 12, ph[k].va, 4);
    put(b, p + 16, ph[k].filesz, 4);
    put(b, p + 20, ph[k].memsz, 4);
    put(b, p + 24, ph[k].flags, 4);
    put(b, p + 28, ph[k].align, 4);
  }
  f = fopen(argv[2], "wb");
  if (!f || fwrite(b.data(), 1, b.size(), f) != b.size() || fclose(f)) {
    perror(argv[2]);
    return 1;
  }
  return 0;
}
