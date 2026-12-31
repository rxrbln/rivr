// rivr - one i386 ELF code section to a flat boot image (System V i386 ABI)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/ldelf.h"
#include "codegen/link.h"
#include "comp/compile.h"
#include <cerrno>

namespace ld {
namespace {
enum { Header = 52,
       Shdr = 40,
       SymSize = 16,
       RelSize = 8,
       Progbits = 1,
       Symtab = 2,
       Rela = 4,
       Relocs = 9,
       Alloc = 2,
       Exec = 4,
       Abs = 0xfff1 };
u32 word(const u8* p) { return (u32)getN(p, 4, false); }
u16 half(const u8* p) { return (u16)getN(p, 2, false); }

void flatImage(const u8* file, u32 len, u32 base, Vec<u8>& image) {
  if (len < Header || word(file) != 0x464c457f || file[4] != 1 || file[5] != 1 || file[6] != 1 ||
      half(file + 16) != 1 || half(file + 18) != EM_386 || word(file + 20) != 1 ||
      half(file + 40) != Header || half(file + 46) != Shdr)
    fatal("ld: expected a relocatable i386 ELF object");
  u32 table = word(file + 32), count = half(file + 48);
  if (table < Header || (u64)table + count * Shdr > len)
    fatal("ld: invalid ELF section table");
  auto section = [&](u32 i) {
    if (!i || i >= count)
      fatal("ld: invalid ELF section index");
    return file + table + i * Shdr;
  };
  auto data = [&](const u8* s) {
    u32 off = word(s + 16);
    if ((u64)off + word(s + 20) > len)
      fatal("ld: truncated ELF section");
    return file + off;
  };
  u32 text = 0;
  for (u32 i = 1; i < count; i++) {
    const u8* s = section(i);
    u32 flags = word(s + 8), size = word(s + 20);
    if (!(flags & Alloc) || !size)
      continue;
    if (text || !(flags & Exec) || word(s + 4) != Progbits)
      fatal("ld: flat i386 images require a single loadable code section");
    if (size - 1 > UINT32_MAX - base)
      fatal("ld: flat image exceeds the i386 address space");
    text = i;
    appendBytes(image, data(s), size);
  }
  if (!text)
    fatal("ld: missing i386 code section");

  for (u32 i = 1; i < count; i++) {
    const u8* r = section(i);
    u32 type = word(r + 4);
    if ((type != Relocs && type != Rela) || word(r + 28) != text)
      continue;
    const u8* syms = section(word(r + 24));
    if (type != Relocs || word(r + 36) != RelSize || word(r + 20) % RelSize ||
        word(syms + 4) != Symtab || word(syms + 36) != SymSize || word(syms + 20) % SymSize)
      fatal("ld: expected i386 REL and symbol tables");
    const u8* rel = data(r);
    const u8* symbols = data(syms);
    for (u32 j = 0; j < word(r + 20); j += RelSize) {
      u32 off = word(rel + j), info = word(rel + j + 4), kind = info & 255;
      if (!kind)
        continue;
      // R_386_32 / PC32, R_386_16 / PC16 and R_386_8 / PC8.
      u32 width = kind <= 2 ? 4 : kind == 20 || kind == 21 ? 2
                              : kind == 22 || kind == 23   ? 1
                                                           : 0;
      if (!width || (u64)off + width > image.n || (info >> 8) >= word(syms + 20) / SymSize)
        fatal("ld: invalid or unsupported i386 relocation %u", kind);
      const u8* sym = symbols + (info >> 8) * SymSize;
      u32 index = half(sym + 14);
      if (index != text && index != Abs)
        fatal("ld: undefined symbol in boot image");
      bool pc = kind == 2 || kind == 21 || kind == 23;
      u32 value = word(sym + 4) + (index == text ? base : 0);
      u32 add = getN(image.p + off, width, false), sign = 1u << (width * 8 - 1);
      value += (add ^ sign) - sign;
      if (pc)
        value -= base + off;
      if (width < 4 && value >= (pc ? sign : 2 * sign) && value < 0u - sign)
        fatal("ld: i386 relocation out of range");
      setN(image.p + off, value, width, false);
    }
  }
}
}  // namespace

int stub(int argc, char** argv) {
  const char *path = nullptr, *out = nullptr;
  bool binary = false, i386 = false;
  u32 base = 0;
  for (int i = 0; i < argc; i++) {
    Name a = argv[i];
    if (a == "-m" && i + 1 < argc && Name(argv[i + 1]) == "elf_i386") {
      i++;
      i386 = true;
    } else if (a == "--oformat" && i + 1 < argc && Name(argv[i + 1]) == "binary") {
      i++;
      binary = true;
    } else if (a == "--image-base=0x0" || a == "--image-base=0")
      continue;
    else if (a == "-Ttext" && i + 1 < argc) {
      char* end;
      const char* v = argv[++i];
      errno = 0;
      u64 n = strtoull(v, &end, 0);
      if (errno || *end || *v < '0' || *v > '9' || n > UINT32_MAX)
        fatal("ld: invalid i386 text address '%s'", v);
      base = n;
    } else if (a == "-o" && i + 1 < argc)
      out = argv[++i];
    else if (!path && !a.empty() && a.front() != '-')
      path = argv[i];
    else
      fatal("ld: unsupported i386 argument '%s'", argv[i]);
  }
  if (!path || !out || !i386 || !binary)
    fatal("ld: expected -m elf_i386 --oformat binary [-Ttext ADDRESS] -o FILE OBJECT");
  Vec<u8> image;
  u32 len;
  char* file = readFile(path, len);
  flatImage((const u8*)file, len, base, image);
  free(file);
  if (!writeFile(out, image, false))
    fatal("ld: cannot write '%s'", out);
  return 0;
}
}  // namespace ld
