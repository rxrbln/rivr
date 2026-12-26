// rivr - test harness: a static ELF64 PA-RISC executable (hppa64, wide mode
// code) as an ELF32 one with the same segments and symbols, for qemu-hppa's
// PA 2.0 CPUs, which run ELF32 in narrow mode only. The code then runs with 32-bit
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
  uint64_t shoff = get(b, 40, 8);
  unsigned shnum = (unsigned)get(b, 60, 2), shent = (unsigned)get(b, 58, 2), shstrndx = (unsigned)get(b, 62, 2);
  struct Sh {
    uint32_t name, type, link, info;
    uint64_t flags, addr, off, size, align, entsize;
  };
  std::vector<Sh> sh;
  for (unsigned k = 0; k < shnum; k++) {
    size_t p = shoff + (size_t)k * shent;
    sh.push_back({(uint32_t)get(b, p, 4), (uint32_t)get(b, p + 4, 4), (uint32_t)get(b, p + 40, 4), (uint32_t)get(b, p + 44, 4),
                  get(b, p + 8, 8), get(b, p + 16, 8), get(b, p + 24, 8), get(b, p + 32, 8), get(b, p + 48, 8),
                  get(b, p + 56, 8)});
  }
  // the symbol tables as ELF32 ones (smaller entries) in place, for the unwinder's names
  for (Sh& s : sh) {
    if (s.type != 2 || s.entsize != 24)
      continue;
    size_t n = s.size / 24;
    for (size_t k = 0; k < n; k++) {
      size_t i = s.off + 24 * k, o = s.off + 16 * k;
      uint64_t name = get(b, i, 4), info = get(b, i + 4, 2), shndx = get(b, i + 6, 2), value = get(b, i + 8, 8),
               size = get(b, i + 16, 8);
      put(b, o, name, 4);
      put(b, o + 4, value, 4);
      put(b, o + 8, size, 4);
      put(b, o + 12, info, 2);
      put(b, o + 14, shndx, 2);
    }
    s.size = 16 * n;
    s.entsize = 16;
    s.align = 4;
  }
  for (size_t k = 0; k < sh.size(); k++) {
    size_t p = shoff + 40 * k;
    const Sh& s = sh[k];
    put(b, p, s.name, 4);
    put(b, p + 4, s.type, 4);
    put(b, p + 8, s.flags, 4);
    put(b, p + 12, s.addr, 4);
    put(b, p + 16, s.off, 4);
    put(b, p + 20, s.size, 4);
    put(b, p + 24, s.link, 4);
    put(b, p + 28, s.info, 4);
    put(b, p + 32, s.align, 4);
    put(b, p + 36, s.entsize, 4);
  }
  // starts the program with argv and envp of 64-bit pointers above the stack pointer (r30, growing up)
  // instead of the narrow kernel's of 32 bits; the word at the end is the program's entry
  static const uint32_t start[] = {
      0x08180254,  // copy %r24,%r20
      0x37d5007e,  // ldo 63(%r30),%r21
      0xd6a01c1a,  // depwi 0,31,6,%r21
      0x08150257,  // copy %r21,%r23
      0x34130004,  // ldi 2,%r19: the vectors
      0x0e8810b6,  // 1: ldw,ma 4(%r20),%r22
      0x88163fed,  // cmpb,<> %r22,%r0,1b
      0x0eb612f0,  // std,ma %r22,8(%r21)
      0xae7f3fdd,  // addib,<> -1,%r19,1b
      0x08000240,  // nop
      0x08170258,  // copy %r23,%r24
      0x36be007e,  // ldo 63(%r21),%r30
      0xd7c01c1a,  // depwi 0,31,6,%r30
      0xe8200000,  // bl .+8,%r1
      0x0c2a1081,  // ldw 5(%r1),%r1: the link has the privilege level 3 in its low bits
      0xe820c000,  // bv %r0(%r1)
      0x08000240,  // nop
      (uint32_t)entry};
  // the ELF32 header and program headers over the ELF64 ones
  for (size_t k = 0; k < 64 + 56 * ph.size(); k++)
    b[k] = 0;
  const uint8_t ident[8] = {0x7f, 'E', 'L', 'F', 1, 2, 1, 3};
  for (int k = 0; k < 8; k++)
    b[k] = ident[k];
  put(b, 16, 2, 2);   // ET_EXEC
  put(b, 18, 15, 2);  // EM_PARISC
  put(b, 20, 1, 4);
  put(b, 24, entry, 4);
  put(b, 28, 52, 4);  // phoff
  put(b, 32, shoff, 4);
  put(b, 36, 0x0214, 4);  // EFA_PARISC_2_0, narrow
  put(b, 40, 52, 2);
  put(b, 42, 32, 2);
  put(b, 44, ph.size(), 2);
  put(b, 46, 40, 2);
  put(b, 48, sh.size(), 2);
  put(b, 50, shstrndx, 2);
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
  // behind the headers, in the page of the code
  const size_t at = 52 + 32 * ph.size();
  for (const Ph& h : ph)
    if (h.type == 1 && h.flags & 1 && h.off < 4096 && h.va % 4096 == h.off && h.off >= at + sizeof(start)) {
      for (size_t k = 0; k < sizeof(start) / 4; k++)
        put(b, at + 4 * k, start[k], 4);
      put(b, 24, h.va - h.off + at, 4);
    }
  f = fopen(argv[2], "wb");
  if (!f || fwrite(b.data(), 1, b.size(), f) != b.size() || fclose(f)) {
    perror(argv[2]);
    return 1;
  }
  return 0;
}
