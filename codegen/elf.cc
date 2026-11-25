// rivr - ELF image writer, ELF32/ELF64 in either byte order
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/link.h"
#include "codegen/dwarf.h"
#include <sys/stat.h>

namespace {

enum { PT_LOAD = 1, PT_GNU_STACK = 0x6474e551 };
enum { PF_X = 1, PF_W = 2, PF_R = 4 };
enum { SHT_PROGBITS = 1, SHT_SYMTAB = 2, SHT_STRTAB = 3 };
enum { SHF_ALLOC = 2, SHF_EXECINSTR = 4 };
enum { STB_LOCAL = 0, STB_GLOBAL = 1, STT_OBJECT = 1, STT_FUNC = 2 };

// fields in target byte order; addresses, offsets and sizes are word sized
struct Out {
  Vec<u8> b;
  bool be, is64;
  void u8_(u64 v) { b.push((u8)v); }
  void u16_(u64 v) { putN(b, v, 2, be); }
  void u32_(u64 v) { putN(b, v, 4, be); }
  void word(u64 v) { putN(b, v, is64 ? 8 : 4, be); }
};

u32 addStr(Vec<u8>& tab, const char* s) {
  u32 o = tab.n;
  while (*s) tab.push((u8)*s++);
  tab.push((u8)0);
  return o;
}

void sym(Out& st, u32 name, u8 info, u16 shndx, u64 value, u64 size) {
  if (st.is64) {
    st.u32_(name); st.u8_(info); st.u8_(0); st.u16_(shndx); st.word(value); st.word(size);
  } else {
    st.u32_(name); st.word(value); st.word(size); st.u8_(info); st.u8_(0); st.u16_(shndx);
  }
}

// ELF64 keeps p_flags next to p_type, ELF32 after p_memsz
void phdr(Out& o, u32 type, u32 flags, u64 off, u64 va, u64 filesz, u64 memsz, u64 align) {
  o.u32_(type);
  if (o.is64) o.u32_(flags);
  o.word(off); o.word(va); o.word(va); o.word(filesz); o.word(memsz);
  if (!o.is64) o.u32_(flags);
  o.word(align);
}

void shdr(Out& o, u32 name, u32 type, u64 flags, u64 addr, u64 off, u64 size, u32 link, u32 info,
          u64 align, u64 entsize) {
  o.u32_(name); o.u32_(type); o.word(flags); o.word(addr); o.word(off);
  o.word(size); o.u32_(link); o.u32_(info); o.word(align); o.word(entsize);
}

void append(Vec<u8>& dst, const Vec<u8>& src) { for (u8 c : src) dst.push(c); }

} // namespace

// the file mirrors the memory layout from the text start on
void buildElf(Vec<u8>& out, Obj& o, Target& T, const Layout& L, bool debug) {
  u64 page = T.pageSize, textVA = L.textVA, roVA = L.roVA;
  bool hasRo = o.rodata.n > 0, is64 = T.is64, be = T.bigEndian, hasStart = o.startSize > 0;
  u64 textOff = page, roOff = textOff + (roVA - textVA);
  u32 ehsize = is64 ? 64 : 52, phsize = is64 ? 56 : 32, shsize = is64 ? 64 : 40, symsize = is64 ? 24 : 16;
  Vec<DebugSection> dbg;
  if (debug) buildDwarf(o, T, textVA, roVA, dbg);

  // section headers in order; indices: 1 .text, 2 .rodata if present
  struct Sec { u32 name, type; u64 flags, addr, off, size; u32 link, info; u64 align, entsize; const Vec<u8>* data; };
  Vec<Sec> secs;
  Vec<u8> shstr, str;
  shstr.push((u8)0);
  secs.push(Sec{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, nullptr});
  secs.push(Sec{addStr(shstr, ".text"), SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR, textVA, textOff, o.text.n, 0, 0, 4, 0, nullptr});
  u16 roIdx = 0;
  if (hasRo) {
    roIdx = (u16)secs.n;
    secs.push(Sec{addStr(shstr, ".rodata"), SHT_PROGBITS, SHF_ALLOC, roVA, roOff, o.rodata.n, 0, 0, 8, 0, nullptr});
  }
  for (DebugSection& d : dbg) secs.push(Sec{addStr(shstr, d.name), SHT_PROGBITS, 0, 0, 0, d.data.n, 0, 0, 1, 0, &d.data});

  Out st{Vec<u8>(), be, is64};
  str.push((u8)0);
  sym(st, 0, 0, 0, 0, 0);
  u32 nlocal = 1;
  if (hasRo)
    for (u32 g = 0; g < o.dataOff.n; g++, nlocal++)
      sym(st, addStr(str, S(o.dataName[g])), STB_LOCAL << 4 | STT_OBJECT, roIdx, roVA + o.dataOff[g],
          (g + 1 < o.dataOff.n ? o.dataOff[g + 1] : o.rodata.n) - o.dataOff[g]);
  if (hasStart) sym(st, addStr(str, "_start"), STB_GLOBAL << 4 | STT_FUNC, 1, textVA + o.startOff, o.startSize);
  for (ObjFunc& f : o.funcs)
    if (f.emitted) sym(st, addStr(str, S(f.name)), STB_GLOBAL << 4 | STT_FUNC, 1, textVA + f.off, f.size);
  u32 symIdx = secs.n;
  secs.push(Sec{addStr(shstr, ".symtab"), SHT_SYMTAB, 0, 0, 0, st.b.n, symIdx + 1, nlocal, 8, symsize, &st.b});
  secs.push(Sec{addStr(shstr, ".strtab"), SHT_STRTAB, 0, 0, 0, str.n, 0, 0, 1, 0, &str});
  u32 nShs = addStr(shstr, ".shstrtab");
  secs.push(Sec{nShs, SHT_STRTAB, 0, 0, 0, shstr.n, 0, 0, 1, 0, &shstr});

  u32 nph = hasRo ? 3 : 2;
  Out img{Vec<u8>(), be, is64};
  const u8 ident[16] = {0x7f, 'E', 'L', 'F', (u8)(is64 ? 2 : 1), (u8)(be ? 2 : 1), 1, 0};
  for (u8 c : ident) img.u8_(c);
  img.u16_(2);              // ET_EXEC
  img.u16_(T.elfMachine);
  img.u32_(1);
  img.word(hasStart ? textVA + o.startOff : 0);
  img.word(ehsize);         // phoff
  u32 shoffPos = img.b.n;
  img.word(0);              // shoff, patched below
  img.u32_(T.elfFlags);
  img.u16_(ehsize); img.u16_(phsize); img.u16_(nph); img.u16_(shsize); img.u16_(secs.n);
  img.u16_(secs.n - 1);     // shstrndx
  phdr(img, PT_LOAD, PF_R | PF_X, textOff, textVA, o.text.n, o.text.n, page);
  if (hasRo) phdr(img, PT_LOAD, PF_R, roOff, roVA, o.rodata.n, o.rodata.n, page);
  phdr(img, PT_GNU_STACK, PF_R | PF_W, 0, 0, 0, 0, 16);

  padTo(img.b, textOff);
  append(img.b, o.text);
  if (hasRo) {
    padTo(img.b, roOff);
    append(img.b, o.rodata);
  }
  // non-allocated sections follow the loaded image
  for (Sec& s : secs) {
    if (!s.data) continue;
    padTo(img.b, alignUp(img.b.n, s.align < 8 ? 8 : s.align));
    s.off = img.b.n;
    append(img.b, *s.data);
  }
  padTo(img.b, alignUp(img.b.n, 8));
  setN(&img.b[shoffPos], img.b.n, is64 ? 8 : 4, be);
  for (Sec& s : secs) shdr(img, s.name, s.type, s.flags, s.addr, s.off, s.size, s.link, s.info, s.align, s.entsize);
  out = std::move(img.b);
}

bool writeElfExec(const char* path, Obj& o, Target& T, u64 base, bool debug) {
  Layout L = layoutAt(o, base + T.pageSize, T.pageSize);
  link(o, T, L);
  Vec<u8> img;
  buildElf(img, o, T, L, debug);
  FILE* fp = fopen(path, "wb");
  if (!fp) return false;
  bool ok = fwrite(img.p, 1, img.n, fp) == img.n;
  ok &= fclose(fp) == 0;
  chmod(path, 0755);
  return ok;
}
