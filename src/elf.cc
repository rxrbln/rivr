// rivr - static ELF64 executable writer and linker
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "target.h"
#include <sys/stat.h>

namespace {

enum { PT_LOAD = 1, PT_GNU_STACK = 0x6474e551 };
enum { PF_X = 1, PF_W = 2, PF_R = 4 };
enum { SHT_PROGBITS = 1, SHT_SYMTAB = 2, SHT_STRTAB = 3 };
enum { SHF_ALLOC = 2, SHF_EXECINSTR = 4 };
enum { STB_LOCAL = 0, STB_GLOBAL = 1, STT_OBJECT = 1, STT_FUNC = 2 };

u32 addStr(Vec<u8>& tab, const char* s) {
  u32 o = tab.n;
  while (*s) tab.push((u8)*s++);
  tab.push((u8)0);
  return o;
}

void sym(Vec<u8>& st, u32 name, u8 info, u16 shndx, u64 value, u64 size) {
  put32(st, name);
  put8(st, info);
  put8(st, 0);
  put16(st, shndx);
  put64(st, value);
  put64(st, size);
}

void phdr(Vec<u8>& b, u32 type, u32 flags, u64 off, u64 va, u64 filesz, u64 memsz, u64 align) {
  put32(b, type); put32(b, flags);
  put64(b, off); put64(b, va); put64(b, va);
  put64(b, filesz); put64(b, memsz); put64(b, align);
}

void shdr(Vec<u8>& b, u32 name, u32 type, u64 flags, u64 addr, u64 off, u64 size, u32 link, u32 info,
          u64 align, u64 entsize) {
  put32(b, name); put32(b, type); put64(b, flags); put64(b, addr); put64(b, off);
  put64(b, size); put32(b, link); put32(b, info); put64(b, align); put64(b, entsize);
}

} // namespace

bool writeElfExec(const char* path, Obj& o, Target& T) {
  u64 page = T.pageSize, base = T.baseAddr;
  bool hasRo = o.rodata.n > 0;
  u64 textOff = page, textVA = base + textOff;
  u64 roOff = alignUp(textOff + o.text.n, page), roVA = base + roOff;

  for (const Reloc& r : o.relocs) {
    u64 P = textVA + r.off;
    u64 S = (r.skind == RS_FUNC ? textVA + o.funcs[r.sym].off : roVA + o.dataOff[r.sym]) + r.addend;
    T.applyReloc(o, r, P, S);
  }

  Vec<u8> shstr, str, st;
  shstr.push((u8)0);
  u32 nText = addStr(shstr, ".text"), nRo = addStr(shstr, ".rodata"), nSym = addStr(shstr, ".symtab"),
      nStr = addStr(shstr, ".strtab"), nShs = addStr(shstr, ".shstrtab");
  str.push((u8)0);
  u16 roIdx = 2;
  sym(st, 0, 0, 0, 0, 0);
  u32 nlocal = 1;
  if (hasRo)
    for (u32 g = 0; g < o.dataOff.n; g++, nlocal++)
      sym(st, addStr(str, S(o.dataName[g])), STB_LOCAL << 4 | STT_OBJECT, roIdx, roVA + o.dataOff[g],
          (g + 1 < o.dataOff.n ? o.dataOff[g + 1] : o.rodata.n) - o.dataOff[g]);
  sym(st, addStr(str, "_start"), STB_GLOBAL << 4 | STT_FUNC, 1, textVA + o.startOff, o.startSize);
  for (ObjFunc& f : o.funcs)
    sym(st, addStr(str, S(f.name)), STB_GLOBAL << 4 | STT_FUNC, 1, textVA + f.off, f.size);

  u32 nph = hasRo ? 3 : 2;
  u32 nsh = hasRo ? 6 : 5;
  Vec<u8> img;
  // ELF header
  const u8 ident[16] = {0x7f, 'E', 'L', 'F', 2, 1, 1, 0};
  for (u8 c : ident) img.push(c);
  put16(img, 2);              // ET_EXEC
  put16(img, T.elfMachine);
  put32(img, 1);
  put64(img, textVA + o.startOff);
  put64(img, 64);             // phoff
  u32 shoffPos = img.n;
  put64(img, 0);              // shoff, patched below
  put32(img, T.elfFlags);
  put16(img, 64); put16(img, 56); put16(img, nph); put16(img, 64); put16(img, nsh);
  put16(img, nsh - 1);        // shstrndx
  phdr(img, PT_LOAD, PF_R | PF_X, textOff, textVA, o.text.n, o.text.n, page);
  if (hasRo) phdr(img, PT_LOAD, PF_R, roOff, roVA, o.rodata.n, o.rodata.n, page);
  phdr(img, PT_GNU_STACK, PF_R | PF_W, 0, 0, 0, 0, 16);

  padTo(img, textOff);
  for (u8 c : o.text) img.push(c);
  if (hasRo) {
    padTo(img, roOff);
    for (u8 c : o.rodata) img.push(c);
  }
  padTo(img, alignUp(img.n, 8));
  u64 symOff = img.n;
  for (u8 c : st) img.push(c);
  u64 strOff = img.n;
  for (u8 c : str) img.push(c);
  u64 shsOff = img.n;
  for (u8 c : shstr) img.push(c);
  padTo(img, alignUp(img.n, 8));
  u64 shoff = img.n;
  for (u32 k = 0; k < 8; k++) img[shoffPos + k] = (u8)(shoff >> (8 * k));

  u32 symIdx = hasRo ? 3 : 2;
  shdr(img, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  shdr(img, nText, SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR, textVA, textOff, o.text.n, 0, 0, 4, 0);
  if (hasRo) shdr(img, nRo, SHT_PROGBITS, SHF_ALLOC, roVA, roOff, o.rodata.n, 0, 0, 8, 0);
  shdr(img, nSym, SHT_SYMTAB, 0, 0, symOff, st.n, symIdx + 1, nlocal, 8, 24);
  shdr(img, nStr, SHT_STRTAB, 0, 0, strOff, str.n, 0, 0, 1, 0);
  shdr(img, nShs, SHT_STRTAB, 0, 0, shsOff, shstr.n, 0, 0, 1, 0);

  FILE* fp = fopen(path, "wb");
  if (!fp) return false;
  bool ok = fwrite(img.p, 1, img.n, fp) == img.n;
  ok &= fclose(fp) == 0;
  chmod(path, 0755);
  return ok;
}
