// rivr - ELF writer, ELF32/ELF64 in either byte order: static executables,
// JIT symbol files and relocatable objects share sections and symbols
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/link.h"
#include "codegen/ldelf.h"
#include <algorithm>
#include "codegen/dwarf.h"
#include <sys/stat.h>

namespace {

enum { ET_REL = 1,
       ET_EXEC = 2,
       ET_DYN = 3 };
enum { PT_LOAD = 1,
       PT_DYNAMIC = 2,
       PT_INTERP = 3,
       PT_PHDR = 6,
       PT_TLS = 7,
       PT_GNU_STACK = 0x6474e551,
       PT_GNU_RELRO = 0x6474e552 };
enum { PF_X = 1,
       PF_W = 2,
       PF_R = 4 };
enum { SHT_PROGBITS = 1,
       SHT_SYMTAB = 2,
       SHT_STRTAB = 3,
       SHT_RELA = 4,
       SHT_HASH = 5,
       SHT_DYNAMIC = 6,
       SHT_NOBITS = 8,
       SHT_REL = 9,
       SHT_DYNSYM = 11,
       SHT_GROUP = 17,
       SHT_SYMTAB_SHNDX = 18,
       SHT_RISCV_ATTRIBUTES = 0x70000003 };
enum { SHN_LORESERVE = 0xff00,
       SHN_XINDEX = 0xffff };
enum { SHF_WRITE = 1,
       SHF_ALLOC = 2,
       SHF_EXECINSTR = 4,
       SHF_INFO_LINK = 0x40,
       SHF_GROUP = 0x200,
       SHF_TLS = 0x400 };
enum { GRP_COMDAT = 1 };
enum { STB_LOCAL = 0,
       STB_GLOBAL = 1,
       STB_WEAK = 2 };
enum { STT_NOTYPE = 0,
       STT_OBJECT = 1,
       STT_FUNC = 2,
       STT_SECTION = 3,
       STT_TLS = 6 };
enum { STV_DEFAULT = 0,
       STV_HIDDEN = 2,
       STV_PROTECTED = 3 };
enum { DT_NULL = 0,
       DT_NEEDED = 1,
       DT_PLTRELSZ = 2,
       DT_PLTGOT = 3,
       DT_HASH = 4,
       DT_STRTAB = 5,
       DT_SYMTAB = 6,
       DT_RELA = 7,
       DT_RELASZ = 8,
       DT_RELAENT = 9,
       DT_STRSZ = 10,
       DT_SYMENT = 11,
       DT_SONAME = 14,
       DT_REL = 17,
       DT_RELSZ = 18,
       DT_RELENT = 19,
       DT_PLTREL = 20,
       DT_JMPREL = 23,
       DT_INIT_ARRAY = 25,
       DT_FINI_ARRAY = 26,
       DT_INIT_ARRAYSZ = 27,
       DT_FINI_ARRAYSZ = 28,
       DT_FLAGS = 30,
       DT_RELACOUNT = 0x6ffffff9,
       DT_RELCOUNT = 0x6ffffffa,
       DT_FLAGS_1 = 0x6ffffffb };
enum { DF_BIND_NOW = 0x8,
       DF_1_NOW = 0x1,
       DF_1_PIE = 0x08000000 };
// the MIPS dynamic section entries (SVR4 MIPS ABI supplement, "Dynamic Section")
enum { DT_MIPS_RLD_VERSION = 0x70000001,
       DT_MIPS_FLAGS = 0x70000005,
       DT_MIPS_BASE_ADDRESS = 0x70000006,
       DT_MIPS_LOCAL_GOTNO = 0x7000000a,
       DT_MIPS_SYMTABNO = 0x70000011,
       DT_MIPS_GOTSYM = 0x70000013,
       RHF_NOTPOT = 2 };

// fields in target byte order; addresses, offsets and sizes are word sized
struct Out {
  Vec<u8> b;
  bool be, is64;
  RIVR_NOINLINE void u8_(u64 v) { b.push((u8)v); }
  RIVR_NOINLINE void u16_(u64 v) { putN(b, v, 2, be); }
  RIVR_NOINLINE void u32_(u64 v) { putN(b, v, 4, be); }
  RIVR_NOINLINE void word(u64 v) { putN(b, v, is64 ? 8 : 4, be); }
};

struct Sec {
  u32 name, type;
  u64 flags, addr, off, size;
  u32 link, info;
  u64 align, entsize;
  const Vec<u8>* data;  // nullptr: no file contents
  bool fixed;           // loaded at off, the others follow in order
};
struct Sym {
  u32 name;
  u8 info;
  u32 shndx;
  u64 value, size;
  u8 other = 0;
};
typedef Sym ElfSym;  // outside the namespace, Sym is an interned string
// mem: memory size above size; pa: the load address where it differs (Harvard)
struct Seg {
  u32 type, flags;
  u64 off, va, size, mem = 0, pa = ~0ull, align = 0;
};

// sections and symbols of one ELF file; locals precede globals in .symtab
struct ElfFile {
  ObjTarget& T;
  bool be, is64;
  Vec<Sec> secs;
  Vec<u8> shstr, str;
  Vec<Sym> locals, globals;
  Vec<Vec<u8>> owned;  // generated section contents

  RIVR_NOINLINE explicit ElfFile(ObjTarget& t) : T(t), be(t.bigEndian), is64(t.elf64()) {
    shstr.push((u8)0);
    str.push((u8)0);
    secs.push(Sec{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, nullptr, false});
  }
  RIVR_NOINLINE u32 section(const char* name, u32 type, u64 flags, u64 addr, u64 size, u64 align, const Vec<u8>* data) {
    secs.push(Sec{putZStr(shstr, name), type, flags, addr, 0, size, 0, 0, align, 0, data, false});
    return secs.n - 1;
  }
  u32 addCName(Vec<u8>& tab, const char* s) const { return putSymName(tab, T, s); }
  RIVR_NOINLINE u32 local(const char* name, u8 type, u32 shndx, u64 value, u64 size, u8 other = 0) {
    locals.push(Sym{*name ? putZStr(str, name) : 0, (u8)(STB_LOCAL << 4 | type), shndx, value, size, other});
    return locals.n;
  }
  RIVR_NOINLINE u32 localC(const char* name, u8 type, u32 shndx, u64 value, u64 size, u8 other = 0) {
    locals.push(Sym{*name ? addCName(str, name) : 0, (u8)(STB_LOCAL << 4 | type), shndx, value, size, other});
    return locals.n;
  }
  // global symbol indices follow all locals, they are final after the last local
  RIVR_NOINLINE u32 global(const char* name, u8 bind, u8 type, u32 shndx, u64 value, u64 size, u8 other = STV_DEFAULT) {
    globals.push(Sym{putZStr(str, name), (u8)(bind << 4 | type), shndx, value, size, other});
    return globals.n - 1;
  }
  RIVR_NOINLINE u32 globalC(const char* name, u8 bind, u8 type, u32 shndx, u64 value, u64 size, u8 other = STV_DEFAULT) {
    globals.push(Sym{addCName(str, name), (u8)(bind << 4 | type), shndx, value, size, other});
    return globals.n - 1;
  }
  u32 globalIndex(u32 g) const { return 1 + locals.n + g; }

  RIVR_NOINLINE void symbol(Out& st, const Sym& s) {
    u16 shndx16 = s.shndx >= SHN_LORESERVE ? (u16)SHN_XINDEX : (u16)s.shndx;
    if (is64) {
      st.u32_(s.name);
      st.u8_(s.info);
      st.u8_(s.other);
      st.u16_(shndx16);
      st.word(s.value);
      st.word(s.size);
    } else {
      st.u32_(s.name);
      st.word(s.value);
      st.word(s.size);
      st.u8_(s.info);
      st.u8_(s.other);
      st.u16_(shndx16);
    }
  }
  // ELF64 keeps p_flags next to p_type, ELF32 after p_memsz
  RIVR_NOINLINE void phdr(Out& o, const Seg& s) {
    o.u32_(s.type);
    if (is64)
      o.u32_(s.flags);
    o.word(s.off);
    o.word(s.va);
    o.word(s.pa != ~0ull ? s.pa : s.va);
    o.word(s.size);
    o.word(s.mem > s.size ? s.mem : s.size);
    if (!is64)
      o.u32_(s.flags);
    o.word(s.align ? s.align : s.type == PT_LOAD ? T.pageSize
                           : s.type == PT_INTERP ? 1
                           : s.type == PT_PHDR   ? (is64 ? 8 : 4)
                                                 : 16);
  }

  // mode: 0 = exec (fixed offs, relro RO before data), 1 = reloc object (relro RW after bss),
  //       2 = shared (.dynamic between relro and data)
  RIVR_NOINLINE u32 addCoreSections(const Obj& o, const Layout& L, u64 textAlign, u32* secIdx, u8 mode,
                                    u64 textOff = 0, u64 roOff = 0, u64 dataOff = 0, u32* dynIdx = nullptr,
                                    u64 dynVA = 0, u64 dynSize = 0, const Vec<u8>* dynData = nullptr,
                                    u64 pltVA = 0, u64 pltSize = 0, const Vec<u8>* pltData = nullptr,
                                    u64 gotPltVA = 0, u64 gotPltSize = 0, const Vec<u8>* gotPltData = nullptr) {
    auto fix = [&](u32 idx, u64 off) {
      if (mode == 0) {
        secs[idx].fixed = true;
        secs[idx].off = off;
      }
    };
    u64 secAl[Global::NONE];
    for (u32 k = 0; k < Global::NONE; k++)
      secAl[k] = (k == Global::TDATA || k == Global::TBSS) ? 1 : 16;
    if (o.ir)
      for (u32 g = 0; g < o.dataSec.n && g < o.ir->globals.n; g++) {
        u8 s = o.dataSec[g];
        if (s < Global::NONE && o.ir->globals[g].align > secAl[s])
          secAl[s] = o.ir->globals[g].align;
      }
    u32 textIdx = section(".text", SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR, L.textVA, o.text.n, textAlign, &o.text);
    fix(textIdx, textOff);
    if (mode == 2 && pltSize)
      section(".plt", SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR, pltVA, pltSize, 16, pltData);
    if (o.rodata.n) {
      secIdx[Global::RODATA] = section(".rodata", SHT_PROGBITS, SHF_ALLOC, L.roVA, o.rodata.n, secAl[Global::RODATA], &o.rodata);
      fix(secIdx[Global::RODATA], roOff);
    }
    auto addRelro = [&]() {
      if (o.relro.n) {
        secIdx[Global::RELRO] = section(".data.rel.ro", SHT_PROGBITS, SHF_ALLOC | (mode ? SHF_WRITE : 0), L.relroVA,
                                        o.relro.n, secAl[Global::RELRO], &o.relro);
        fix(secIdx[Global::RELRO], roOff + (L.relroVA - L.roVA));
      }
    };
    if (mode != 1)
      addRelro();
    if (mode == 2 && dynIdx)
      *dynIdx = section(".dynamic", SHT_DYNAMIC, SHF_ALLOC | SHF_WRITE, dynVA, dynSize, is64 ? 8 : 4, dynData);
    if (mode == 2 && gotPltSize)
      section(".got.plt", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE, gotPltVA, gotPltSize, is64 ? 8 : 4, gotPltData);
    if (o.data.n) {
      secIdx[Global::DATA] = section(".data", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE, L.dataVA, o.data.n, secAl[Global::DATA], &o.data);
      fix(secIdx[Global::DATA], dataOff);
    }
    if (o.tdata.n) {
      secIdx[Global::TDATA] = section(".tdata", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE | SHF_TLS, L.tdataVA, o.tdata.n, secAl[Global::TDATA], &o.tdata);
      fix(secIdx[Global::TDATA], dataOff + (L.tdataVA - L.dataVA));
    }
    if (o.tbss) {
      secIdx[Global::TBSS] = section(".tbss", SHT_NOBITS, SHF_ALLOC | SHF_WRITE | SHF_TLS, L.tbssVA, o.tbss, secAl[Global::TBSS], nullptr);
      fix(secIdx[Global::TBSS], dataOff + (L.tdataVA - L.dataVA) + o.tdata.n);
    }
    if (o.bss) {
      secIdx[Global::BSS] = section(".bss", SHT_NOBITS, SHF_ALLOC | SHF_WRITE, L.bssVA, o.bss, secAl[Global::BSS], nullptr);
      fix(secIdx[Global::BSS], dataOff + (L.bssVA - L.dataVA));
    }
    if (mode == 1)
      addRelro();
    return textIdx;
  }

  RIVR_NOINLINE void finish(Vec<u8>& out, u16 type, u64 entry, const Vec<Seg>& segs) {
    u32 ehsize = is64 ? 64 : 52, phsize = is64 ? 56 : 32, shsize = is64 ? 64 : 40;
    Out st{Vec<u8>(), be, is64};
    bool needShndx = false;
    symbol(st, Sym{0, 0, 0, 0, 0});
    for (Sym& s : locals) {
      needShndx |= s.shndx >= SHN_LORESERVE;
      symbol(st, s);
    }
    for (Sym& s : globals) {
      needShndx |= s.shndx >= SHN_LORESERVE;
      symbol(st, s);
    }
    u32 symIdx = secs.n;
    for (Sec& s : secs)
      if ((s.type == SHT_RELA || s.type == SHT_REL || s.type == SHT_GROUP) && !s.link)
        s.link = symIdx;
    {
      Sec& sy = secs[section(".symtab", SHT_SYMTAB, 0, 0, st.b.n, 8, &st.b)];
      sy.link = symIdx + 1;
      sy.info = 1 + locals.n;
      sy.entsize = is64 ? 24 : 16;
    }
    section(".strtab", SHT_STRTAB, 0, 0, str.n, 1, &str);
    Out shndxTab{Vec<u8>(), be, is64};
    if (needShndx) {
      shndxTab.u32_(0);
      for (const Sym& s : locals)
        shndxTab.u32_(s.shndx);
      for (const Sym& s : globals)
        shndxTab.u32_(s.shndx);
      u32 xi = section(".symtab_shndx", SHT_SYMTAB_SHNDX, 0, 0, shndxTab.b.n, 4, &shndxTab.b);
      secs[xi].link = symIdx;
      secs[xi].entsize = 4;
    }
    u32 shstrIdx = secs.n;
    u32 nShs = putZStr(shstr, ".shstrtab");
    secs.push(Sec{nShs, SHT_STRTAB, 0, 0, 0, shstr.n, 0, 0, 1, 0, &shstr, false});
    bool extSec = secs.n >= SHN_LORESERVE;
    if (extSec) {
      secs[0].size = secs.n;
      secs[0].link = shstrIdx;
    }

    Out img{Vec<u8>(), be, is64};
    const u8 ident[16] = {0x7f, 'E', 'L', 'F', (u8)(is64 ? 2 : 1), (u8)(be ? 2 : 1), 1, T.elfOsabi};
    appendBytes(img.b, ident, 16);
    img.u16_(type);
    img.u16_(T.elfMachine);
    img.u32_(1);
    img.word(entry);
    img.word(segs.n ? ehsize : 0);  // phoff
    u32 shoffPos = img.b.n;
    img.word(0);  // shoff, patched below
    img.u32_(T.elfFlags | (type == ET_DYN ? T.elfFlagsShared : 0));
    img.u16_(ehsize);
    img.u16_(segs.n ? phsize : 0);
    img.u16_(segs.n);
    img.u16_(shsize);
    img.u16_(extSec ? 0 : secs.n);
    img.u16_(extSec ? (u32)SHN_XINDEX : shstrIdx);  // shstrndx
    for (const Seg& s : segs)
      phdr(img, s);
    for (Sec& s : secs) {
      if (!s.fixed || !s.data)
        continue;
      if (s.off < img.b.n)
        fatal("internal: an ELF section over what precedes it");
      padTo(img.b, s.off);
      appendBytes(img.b, *s.data);
    }
    for (Sec& s : secs) {
      if (s.fixed || !s.type)
        continue;
      padTo(img.b, alignUp(img.b.n, s.align < 8 ? 8 : s.align));
      s.off = img.b.n;
      if (s.data)
        appendBytes(img.b, *s.data);
    }
    padTo(img.b, alignUp(img.b.n, 8));
    setN(&img.b[shoffPos], img.b.n, is64 ? 8 : 4, be);
    for (Sec& s : secs) {
      img.u32_(s.name);
      img.u32_(s.type);
      img.word(s.flags);
      img.word(s.addr);
      img.word(s.off);
      img.word(s.size);
      img.u32_(s.link);
      img.u32_(s.info);
      img.word(s.align);
      img.word(s.entsize);
    }
    out = std::move(img.b);
  }
};

// data objects and functions: locals first, then globals (built-in data and local functions are not exported)
void addSymbols(ElfFile& e, const Obj& o, u32 textIdx, const u32* secIdx, u64 textVA, const Layout& L, u8 startBind,
                Vec<u32>* funcSym = nullptr, Vec<u32>* dataSym = nullptr, u8 funcOther = STV_DEFAULT,
                const Vec<u32>* fSecOv = nullptr, const Vec<u32>* fOffOv = nullptr,
                const Vec<u32>* dSecOv = nullptr, const Vec<u64>* dOffOv = nullptr, u32 startOffOv = ~0u,
                const Vec<Pair<u32, u32>>* litMap = nullptr) {
  if (e.T.codeMap)
    e.local(e.T.codeMap, STT_NOTYPE, textIdx, textVA, 0);
  if (litMap) {
    for (const Pair<u32, u32>& p : *litMap) {
      e.local("$d", STT_NOTYPE, p.first, textVA + p.second, 0);
      e.local(e.T.codeMap, STT_NOTYPE, p.first, textVA + p.second + 4, 0);
    }
  } else {
    for (u32 off : o.literalWords) {
      e.local("$d", STT_NOTYPE, textIdx, textVA + off, 0);
      e.local(e.T.codeMap, STT_NOTYPE, textIdx, textVA + off + 4, 0);
    }
  }
  if (dataSym)
    dataSym->assign(o.dataOff.n, 0);
  if (funcSym)
    funcSym->resize(o.funcs.n);
  for (bool global : {false, true}) {
    if (global && o.startSize)
      e.globalC(e.T.startSym, startBind, STT_FUNC, textIdx,
                textVA + (startOffOv != ~0u ? startOffOv : o.startOff), o.startSize);
    for (u32 g = 0; g < o.dataOff.n; g++)
      if ((bool)o.dataExport[g] == global && o.dataSec[g] != Global::NONE) {
        u32 si = (dSecOv && (*dSecOv)[g]) ? (*dSecOv)[g] : secIdx[o.dataSec[g]];
        u64 va = dOffOv ? (*dOffOv)[g] : dataAddr(o, L, g);
        u8 st = (g < o.dataTls.n && o.dataTls[g]) ? STT_TLS : STT_OBJECT;
        u32 idx = global ? e.globalIndex(e.globalC(S(o.dataName[g]), o.dataExport[g] == 2 ? STB_WEAK : STB_GLOBAL, st, si, va, o.dataSize[g],
                                                   o.dataHidden[g] ? STV_HIDDEN : STV_DEFAULT))
                         : e.localC(S(o.dataName[g]), st, si, va, o.dataSize[g]);
        if (dataSym)
          (*dataSym)[g] = idx;
      }
    for (u32 i = 0; i < o.funcs.n; i++)
      if (o.funcs[i].emitted && (bool)o.funcs[i].local != global) {
        u32 si = (fSecOv && (*fSecOv)[i]) ? (*fSecOv)[i] : textIdx;
        u64 va = fOffOv ? (*fOffOv)[i] : textVA + o.funcs[i].off;
        u32 idx = global ? e.globalIndex(e.globalC(S(o.funcs[i].name), o.funcs[i].weak ? STB_WEAK : STB_GLOBAL, STT_FUNC, si, va,
                                                   o.funcs[i].size, (u8)(funcOther | o.funcs[i].other)))
                         : e.localC(S(o.funcs[i].name), STT_FUNC, si, va, o.funcs[i].size, o.funcs[i].other);
        if (global && funcSym && o.funcs[i].alias)
          e.globalC(S(o.funcs[i].alias), o.funcs[i].weak ? STB_WEAK : STB_GLOBAL, STT_FUNC, si, va, o.funcs[i].size, (u8)(funcOther | o.funcs[i].other));
        if (funcSym)
          (*funcSym)[i] = idx;
      }
  }
}

template <class Make>
static u32 internUndef(Vec<u32>& byName, ::Sym name, Make&& make) {
  if (byName.n <= name)
    byName.resize(name + 1);
  if (!byName[name])
    byName[name] = make();
  return byName[name];
}

// one RELA entry: offset, symbol and type, addend; a REL entry instead (and
// SH's) keeps the addend in the size bytes at off of the section's data
void rela(Out& r, ObjTarget& T, u64 off, u32 sym, u32 type, i64 addend, Vec<u8>& sec, u32 size) {
  r.word(off);
  r.word(T.elfRelInfo(sym, type));
  if (T.elfRel || T.relaInField)
    T.relAddend(type, &sec[off], addend, size);
  if (!T.elfRel)
    r.word(T.relaInField ? 0 : (u64)addend);
}

// RELA records by offset, those of one offset in their order
static void sortRelas(Out& r) {
  u32 W = r.is64 ? 8 : 4, n = r.b.n / (3 * W);
  Vec<Pair<u64, u32>> order;
  for (u32 k = 0; k < n; k++)
    order.push(Pair<u64, u32>{getN(&r.b[k * 3 * W], W, r.be), k});
  std::sort(order.p, order.p + n, [](const Pair<u64, u32>& a, const Pair<u64, u32>& b) {
    return a.first != b.first ? a.first < b.first : a.second < b.second;
  });
  Vec<u8> out;
  out.reserve(r.b.n);
  for (const Pair<u64, u32>& p : order)
    for (u32 k = 0; k < 3 * W; k++)
      out.push(r.b[p.second * 3 * W + k]);
  r.b = std::move(out);
}

// The file offsets of an executable's text, read-only and writable data: one
// after the other behind the headers. Each segment is at the address of its
// page plus its offset in that page (the gABI: p_vaddr and p_offset are
// congruent modulo p_align), so pages of 64 KB (PowerPC, AArch64, MIPS)
// cost no file bytes.
const u64 headRoom = 512;  // the ELF header and 8 program headers
const u64 segAlign = 64;   // of a segment's first byte: the code's and the data's largest

struct FileOffs {
  u64 text, ro, data;
};

FileOffs fileOffs(const Obj& o) {
  FileOffs f;
  f.text = headRoom;
  u64 roAl = sectAlign(o, Global::RODATA, segAlign);
  if (o.relro.n)
    roAl = std::max(roAl, sectAlign(o, Global::RELRO, segAlign));
  f.ro = alignUp(f.text + o.text.n, roAl);
  // only zeroed data: no offset, an aligned one could be behind the file's end
  f.data = o.data.n || o.tdata.n ? alignUp(f.ro + roBytes(o), sectAlign(o, Global::DATA, segAlign)) : 0;
  return f;
}

static void checkFits(const Obj& o, const ObjTarget& T, const Layout& L) {
  u64 code = L.loadVA + (L.bssVA - L.roVA), data = L.bssVA + o.bss - T.dataVA;
  if (code > T.codeMem)
    fatal("the program takes %llu bytes of code memory, %s has %llu", (unsigned long long)code, T.name, (unsigned long long)T.codeMem);
  if (data > T.dataMem)
    fatal("the data takes %llu bytes, %s has %llu", (unsigned long long)data, T.name, (unsigned long long)T.dataMem);
}

Layout layoutFile(const Obj& o, u64 base, u64 page) {
  FileOffs f = fileOffs(o);
  Layout L;
  u64 relroAl = sectAlign(o, Global::RELRO);
  u64 bssAl = sectAlign(o, Global::BSS);
  L.textVA = base + page + f.text;
  L.roVA = alignUp(L.textVA + o.text.n, page) + f.ro % page;
  L.relroVA = L.roVA + alignUp(o.rodata.n, relroAl);
  L.dataVA = alignUp(L.roVA + roBytes(o), page) + f.data % page;
  layoutTls(o, L, bssAl);
  L.loadVA = L.roVA;
  return L;
}

}  // namespace

// The places of a program that hold parts of its own addresses, against the symbols of the sections with
// their targets, as a linker keeps them (ld -q)
static void addressRelocs(ElfFile& e, const Obj& o, ObjTarget& T, const Layout& L, u32 textIdx, Out& out) {
  const u32 sections = e.secs.n;
  Vec<u32> syms;
  for (u32 i = textIdx; i < sections; i++)
    syms.push(e.local("", STT_SECTION, i, e.secs[i].addr, 0));
  auto add = [&](u64 at, u32 type, u64 S, i64 addend) {
    u32 i = sections - 1;
    while (i > textIdx && e.secs[i].addr > S)
      i--;
    out.word(at);
    out.word(T.elfRelInfo(syms[i - textIdx], type));
    out.word(S + addend - e.secs[i].addr);
  };
  Vec<ElfReloc> rs;
  for (const Reloc& r : o.relocs) {
    u64 S = symAddr(o, L, r.skind, r.sym);
    if (r.kind >= 32 || !(T.keepRelocs >> r.kind & 1) || !S || (r.skind == RS_DATA && o.dataTls[r.sym]))
      continue;
    rs.clear();
    T.elfRelocs(r, rs);
    for (const ElfReloc& x : rs)
      add(L.textVA + x.off, x.type, S, r.addend + x.addend);
  }
  for (const DataReloc& r : o.dataRelocs)
    if (u64 S = symAddr(o, L, r.skind, r.sym))
      add((r.sect == Global::RELRO ? L.relroVA : L.dataVA) + r.off, T.elfAbsWord, S, r.addend);
  Sec& s = e.secs[e.section(".rela.text", SHT_RELA, SHF_INFO_LINK, 0, out.b.n, out.is64 ? 8 : 4, &out.b)];
  s.info = textIdx;
  s.entsize = out.is64 ? 24 : 12;
}

void buildElf(Vec<u8>& out, Obj& o, ObjTarget& T, const Layout& L, bool debug) {
  ElfFile e(T);
  FileOffs fo = fileOffs(o);
  u64 textOff = fo.text, roOff = fo.ro, dataOff = fo.data;
  // Harvard: the data image follows the text in the file as in the code memory
  if (T.dataVA) {
    textOff = 256;
    roOff = textOff + (L.loadVA - L.textVA);
    dataOff = roOff + (L.dataVA - L.roVA);
  }
  bool hasRo = roBytes(o) > 0, hasData = o.data.n || o.tdata.n || o.bss, hasTls = o.tdata.n || o.tbss;
  Vec<DebugSection> dbg;
  if (debug)
    buildDwarf(o, T, L, dbg);

  u32 secIdx[Global::NONE] = {};  // by Global::Sect
  u32 textIdx = e.addCoreSections(o, L, 64, secIdx, 0, textOff, roOff, dataOff);
  Out moved{Vec<u8>(), T.bigEndian, T.elf64()};
  if (T.keepRelocs)
    addressRelocs(e, o, T, L, textIdx, moved);
  for (DebugSection& d : dbg)
    e.section(d.name, SHT_PROGBITS, 0, 0, d.data.n, 1, &d.data);
  addSymbols(e, o, textIdx, secIdx, L.textVA, L, STB_GLOBAL);

  Vec<Seg> segs;
  // with the headers, whose address the kernel then gives __rv_tls_start (AT_PHDR)
  u64 head = (hasTls || o.ir->tlsStart >= 0) && !T.dataVA ? textOff : 0;
  segs.push(Seg{PT_LOAD, PF_R | PF_X, textOff - head, L.textVA - head, o.text.n + head});
  if (T.dataVA) {
    u64 img = L.bssVA - L.roVA;
    if (img + o.bss)
      segs.push(Seg{PT_LOAD, PF_R | PF_W, roOff, L.roVA, img, img + o.bss, L.loadVA});
    e.finish(out, ET_EXEC, o.startSize ? L.textVA + o.startOff : 0, segs);
    return;
  }
  if (hasRo)
    segs.push(Seg{PT_LOAD, PF_R, roOff, L.roVA, roBytes(o)});
  // writable data and the zeroed rest in memory
  if (hasData) {
    u64 dataFileSz = o.tdata.n ? (L.tdataVA - L.dataVA) + o.tdata.n : o.data.n;
    segs.push(Seg{PT_LOAD, PF_R | PF_W, dataOff, L.dataVA, dataFileSz, (L.bssVA - L.dataVA) + o.bss});
  }
  if (hasTls)
    segs.push(Seg{PT_TLS, PF_R, o.tdata.n ? dataOff + (L.tdataVA - L.dataVA) : 0, L.tdataVA, o.tdata.n, L.tlsMemsz,
                  ~0ull, o.tlsAlign});
  segs.push(Seg{PT_GNU_STACK, PF_R | PF_W, 0, 0, 0});
  e.finish(out, ET_EXEC, o.startSize ? L.textVA + o.startOff : 0, segs);
}

void buildSyms(Vec<u8>& out, const Obj& o, const ObjTarget& T, const Layout& L, Vec<u32>* values) {
  const u32 HEADER = 64, SECTION = 64, SYMBOL = 24;
  Out sym{Vec<u8>(), T.bigEndian, true}, h{Vec<u8>(), T.bigEndian, true};
  Vec<u8> str;
  str.push(0);
  sym.b.resize(SYMBOL);
  for (const ObjFunc& f : o.funcs)
    if (f.emitted) {
      sym.u32_(str.n);
      putZStr(str, S(f.name));
      sym.u8_(STB_GLOBAL << 4 | STT_FUNC);
      sym.u8_(0);
      sym.u16_(1);
      if (values)
        values->push(HEADER + sym.b.n);
      sym.word(L.textVA + f.off);
      sym.word(f.size);
    }
  u64 strOff = HEADER + sym.b.n, shOff = alignUp(strOff + str.n, 8);
  for (u8 c : {0x7f, (int)'E', (int)'L', (int)'F', 2, T.bigEndian ? 2 : 1, 1})
    h.u8_(c);
  padTo(h.b, 16);
  h.u16_(ET_EXEC);
  h.u16_(T.elfMachine);
  h.u32_(1);
  for (u64 v : {(u64)0, (u64)0, shOff})
    h.word(v);
  h.u32_(0);
  for (u32 v : {HEADER, 0u, 0u, SECTION, 3u, 2u})
    h.u16_(v);
  appendBytes(h.b, sym.b);
  appendBytes(h.b, str);
  padTo(h.b, shOff + SECTION);
  auto section = [&](u32 type, u64 off, u64 size, u32 link, u64 ent) {
    h.u32_(0);
    h.u32_(type);
    for (u64 v : {(u64)0, (u64)0, off, size})
      h.word(v);
    h.u32_(link);
    h.u32_(0);
    h.word(1);
    h.word(ent);
  };
  section(SHT_SYMTAB, HEADER, sym.b.n, 2, SYMBOL);
  section(SHT_STRTAB, strOff, str.n, 0, 0);
  out = std::move(h.b);
}

// Unlinked code and data at address 0 with RELA relocations (REL ones where
// the target keeps the addends in the fields, written into the bytes as
// link() writes values; text fields of 4 bytes). Objects with
// main carry a weak _start, so they link standalone and a C runtime's wins.
// Build Linux kernel .BTF and .BTF.ext sections for EM_BPF relocatable objects.
static void buildBtf(const Obj& o, ObjTarget& T, const Vec<u32>& fSecOv, const Vec<u32>& fOffOv,
                     const Vec<u32>& customCodeSyms, const Vec<u32>& customCodeIdx,
                     const Vec<u32>& dSecOv, const Vec<u64>& dOffOv,
                     const Vec<u32>& customDataSyms, const Vec<u32>& customDataIdx,
                     Vec<u8>& btfOut, Vec<u8>& extOut) {
  Out types{Vec<u8>(), T.bigEndian, true};
  Vec<u8> strs;
  strs.push(0);
  // Deduplicated BTF string table (prevents repeating file/section names per LineRow).
  Vec<u32> strOff;
  auto addStr = [&](const char* s) -> u32 {
    if (!*s)
      return 0;
    ::Sym id = strtab.intern(std::string_view(s));
    return internUndef(strOff, id, [&]() { return putZStr(strs, s); });
  };
  auto btfType = [&](u32 nameOff, u32 kind, u32 vlen, u32 sizeOrType) {
    types.u32_(nameOff);
    types.u32_(((kind & 0x1f) << 24) | (vlen & 0xffff));
    types.u32_(sizeOrType);
  };
  // Type 1: u8, Type 2: u64 (BTF_KIND_INT = 1)
  btfType(addStr("u8"), 1, 0, 1);
  types.u32_(8);
  btfType(addStr("u64"), 1, 0, 8);
  types.u32_(64);
  u32 nextId = 3;

  // BTF_KIND_ARRAY (3) + BTF_KIND_VAR (14) + BTF_KIND_DATASEC (15) for custom data sections
  for (u32 c = 0; c < customDataSyms.n; c++) {
    struct VarInfo {
      u32 id, off, sz;
    };
    Vec<VarInfo> vars;
    u32 secSz = 0;
    for (u32 g = 0; g < o.dataOff.n; g++) {
      if (dSecOv[g] != customDataIdx[c] || !o.dataName[g] || !o.dataSize[g])
        continue;
      u32 arrId = nextId++;
      btfType(0, 3, 0, 0);  // BTF_KIND_ARRAY
      types.u32_(1);        // elem type = u8
      types.u32_(2);        // index type = u64
      types.u32_((u32)o.dataSize[g]);
      u32 varId = nextId++;
      btfType(addStr(S(o.dataName[g])), 14, 0, arrId);  // BTF_KIND_VAR
      types.u32_(o.dataExport[g] ? 1 : 0);              // linkage: GLOBAL / STATIC
      u32 end = (u32)(dOffOv[g] + o.dataSize[g]);
      if (end > secSz)
        secSz = end;
      vars.push(VarInfo{varId, (u32)dOffOv[g], (u32)o.dataSize[g]});
    }
    if (vars.n) {
      nextId++;
      btfType(addStr(S(customDataSyms[c])), 15, vars.n, secSz);  // BTF_KIND_DATASEC
      for (const VarInfo& v : vars) {
        types.u32_(v.id);
        types.u32_(v.off);
        types.u32_(v.sz);
      }
    }
  }

  Vec<u32> funcTypeId;
  funcTypeId.assign(o.funcs.n, 0);
  for (u32 fi = 0; fi < o.funcs.n; fi++) {
    const ObjFunc& f = o.funcs[fi];
    if (!f.emitted)
      continue;
    u32 np = (o.ir && fi < o.ir->funcs.n && o.ir->funcs[fi]) ? o.ir->funcs[fi]->nparams : 0;
    u32 protoId = nextId++;
    btfType(0, 13, np, 2);  // BTF_KIND_FUNC_PROTO: ret = u64
    for (u32 p = 0; p < np; p++) {
      types.u32_(0);
      types.u32_(2);
    }
    u32 fnId = nextId++;
    btfType(addStr(S(f.name)), 12, f.local ? 0 : 1, protoId);  // BTF_KIND_FUNC
    funcTypeId[fi] = fnId;
  }

  // .BTF.ext func_info grouped by code section (.text + any custom code sections)
  Out finfo{Vec<u8>(), T.bigEndian, true};
  finfo.u32_(8);  // func_info_rec_size = sizeof(bpf_func_info)
  auto emitSecFuncs = [&](const char* secName, u32 matchIdx, bool isText) {
    Vec<Pair<u32, u32>> recs;
    for (u32 fi = 0; fi < o.funcs.n; fi++) {
      if (!funcTypeId[fi])
        continue;
      bool inSec = isText ? (fSecOv[fi] == 0) : (fSecOv[fi] == matchIdx);
      if (inSec)
        recs.push(makePair(fOffOv[fi], funcTypeId[fi]));
    }
    if (!recs.n)
      return;
    finfo.u32_(addStr(secName));
    finfo.u32_(recs.n);
    for (const auto& r : recs) {
      finfo.u32_(r.first);
      finfo.u32_(r.second);
    }
  };
  emitSecFuncs(".text", 0, true);
  for (u32 c = 0; c < customCodeSyms.n; c++)
    emitSecFuncs(S(customCodeSyms[c]), customCodeIdx[c], false);

  // .BTF.ext line_info grouped by code section in O(L log F) when -g line rows are present
  Out linfo{Vec<u8>(), T.bigEndian, true};
  if (o.lines.n) {
    linfo.u32_(16);  // line_info_rec_size = sizeof(bpf_line_info)
    struct BSpan {
      u32 off, end, fi, secBucket;
    };
    Vec<BSpan> spans;
    for (u32 fi = 0; fi < o.funcs.n; fi++) {
      if (!o.funcs[fi].emitted)
        continue;
      u32 bk = 0;
      if (fSecOv[fi])
        for (u32 c = 0; c < customCodeIdx.n; c++)
          if (customCodeIdx[c] == fSecOv[fi]) {
            bk = c + 1;
            break;
          }
      spans.push(BSpan{o.funcs[fi].off, o.funcs[fi].off + o.funcs[fi].size, fi, bk});
    }
    std::sort(spans.p, spans.p + spans.n, [](const BSpan& a, const BSpan& b) { return a.off < b.off; });
    struct LRec {
      u32 off, fileOff, line;
    };
    Vec<Vec<LRec>> buckets;
    buckets.resize(1 + customCodeSyms.n);
    for (const LineRow& l : o.lines) {
      u32 lo = (u32)(std::lower_bound(spans.p, spans.p + spans.n, l.off,
                                      [](const BSpan& s, u32 off) { return s.end <= off; }) -
                     spans.p);
      if (lo < spans.n && l.off >= spans[lo].off && l.off < spans[lo].end) {
        u32 fi = spans[lo].fi;
        const char* fn = (l.file < srcFiles.n) ? srcFiles[l.file].name : "";
        buckets[spans[lo].secBucket].push(LRec{fOffOv[fi] + (l.off - o.funcs[fi].off), addStr(fn), l.line});
      }
    }
    for (u32 bk = 0; bk < buckets.n; bk++) {
      if (!buckets[bk].n)
        continue;
      const char* secName = bk == 0 ? ".text" : S(customCodeSyms[bk - 1]);
      linfo.u32_(addStr(secName));
      linfo.u32_(buckets[bk].n);
      for (const LRec& r : buckets[bk]) {
        linfo.u32_(r.off);
        linfo.u32_(r.fileOff);
        linfo.u32_(0);
        linfo.u32_(r.line << 10);
      }
    }
  }

  // Assemble .BTF header (24 bytes) + types + strings
  Out btf{Vec<u8>(), T.bigEndian, true};
  btf.u16_(0xeb9f);  // BTF_MAGIC
  btf.u8_(1);        // BTF_VERSION
  btf.u8_(0);        // flags
  btf.u32_(24);      // hdr_len
  btf.u32_(0);       // type_off
  btf.u32_(types.b.n);
  btf.u32_(types.b.n);  // str_off
  btf.u32_(strs.n);
  u32 bOff = btf.b.n;
  btf.b.resize(bOff + types.b.n + strs.n);
  if (types.b.n)
    memcpy(&btf.b[bOff], types.b.p, types.b.n);
  if (strs.n)
    memcpy(&btf.b[bOff + types.b.n], strs.p, strs.n);
  btfOut = std::move(btf.b);

  // Assemble .BTF.ext header (32 bytes) + func_info + line_info
  Out ext{Vec<u8>(), T.bigEndian, true};
  ext.u16_(0xeb9f);
  ext.u8_(1);
  ext.u8_(0);
  ext.u32_(32);                     // hdr_len
  ext.u32_(0);                      // func_info_off
  ext.u32_(finfo.b.n);              // func_info_len
  ext.u32_(finfo.b.n);              // line_info_off
  ext.u32_(linfo.b.n);              // line_info_len
  ext.u32_(finfo.b.n + linfo.b.n);  // core_relo_off
  ext.u32_(0);                      // core_relo_len
  u32 eOff = ext.b.n;
  ext.b.resize(eOff + finfo.b.n + linfo.b.n);
  if (finfo.b.n)
    memcpy(&ext.b[eOff], finfo.b.p, finfo.b.n);
  if (linfo.b.n)
    memcpy(&ext.b[eOff + finfo.b.n], linfo.b.p, linfo.b.n);
  extOut = std::move(ext.b);
}

void buildElfObject(Vec<u8>& out, Obj& o, ObjTarget& T, bool debug) {
  ElfFile e(T);
  Vec<DebugSection> dbg;
  Layout L0;
  if (debug)
    buildDwarf(o, T, L0, dbg);
  // the RELA addends carry the values: zero fields, as GNU ld's i860 adds them
  for (DebugSection& s : dbg)
    for (DwarfFix& f : s.fixes)
      setN(&s.data[f.off], 0, f.size, T.bigEndian);
  const char* rel = T.elfRel ? ".rel" : ".rela";
  // Custom ELF sections from section("...") attributes, plus per-symbol COMDAT
  // sections (.text.<sym> / .<sec>.<sym>) for STB_WEAK C++ inline/template symbols.
  Vec<u32> fSecName, dSecName;
  fSecName.assign(o.funcs.n, 0);
  for (u32 i = 0; i < o.funcs.n; i++) {
    if (!o.funcs[i].emitted)
      continue;
    if (o.funcs[i].section) {
      fSecName[i] = o.funcs[i].section;
    } else if (o.funcs[i].name && (o.funcSections || (!o.funcs[i].local && o.funcs[i].weak))) {
      StrBuf sn;
      sn.put(".text.").put(S(o.funcs[i].name));
      fSecName[i] = sn.intern();
    }
  }
  dSecName.assign(o.dataOff.n, 0);
  for (u32 g = 0; g < o.dataOff.n; g++) {
    if (o.dataSec[g] == Global::NONE)
      continue;
    if (g < o.dataSection.n && o.dataSection[g]) {
      dSecName[g] = o.dataSection[g];
    } else if (o.dataName[g] && (o.dataSections || (g < o.dataExport.n && o.dataExport[g] == 2))) {
      static const char* const pfx[] = {".rodata.", ".data.", ".bss.", ".data.rel.ro.", ".tdata.", ".tbss."};
      StrBuf sn;
      sn.put(pfx[o.dataSec[g]]).put(S(o.dataName[g]));
      dSecName[g] = sn.intern();
    }
  }
  bool anyEhSites = false;
  for (const ObjFunc& of : o.funcs)
    if (of.emitted && of.ehSites.n) {
      anyEhSites = true;
      break;
    }
  // loop heads align within it (Emitter::loopAlign)
  // linker relaxation: not with code lengths in tables (DWARF, frames) or split sections
  bool relax = T.linkRelax && !debug && o.ehSyms < 0 && !o.emitEhFrame && !anyEhSites;
  for (u32 i = 0; i < o.funcs.n; i++)
    relax &= !o.funcs[i].emitted || !fSecName[i];
  u32 secIdx[Global::NONE] = {};  // by Global::Sect
  // gp's range as the linker counts it shrinks by the largest section alignment
  u32 textIdx = e.addCoreSections(o, L0, T.linkRelax ? o.usedAlign : o.textAlign, secIdx, 1);

  Vec<u32> cCodeSyms, cDataSyms;
  Vec<i32> cCodeWeakFn, cDataWeakGlob;
  Vec<i32> fCustomIdx, dCustomIdx;
  Vec<u8> cDataWrite;
  Vec<i32> byName;  // by name: its section
  auto shared = [&](::Sym name) -> i32& {
    while (byName.n <= name)
      byName.push(-1);
    return byName[name];
  };
  fCustomIdx.assign(o.funcs.n, -1);
  dCustomIdx.assign(o.dataOff.n, -1);
  u32 nComdat = 0;
  for (u32 i = 0; i < o.funcs.n; i++)
    if (o.funcs[i].emitted && fSecName[i]) {
      bool isComdat = !o.funcs[i].section && !o.funcs[i].local && o.funcs[i].weak;
      i32 found = isComdat ? -1 : shared(fSecName[i]);
      if (found < 0) {
        found = (i32)cCodeSyms.n;
        if (!isComdat)
          shared(fSecName[i]) = found;
        cCodeSyms.push(fSecName[i]);
        cCodeWeakFn.push(isComdat ? (i32)i : -1);
        if (isComdat)
          nComdat++;
      }
      fCustomIdx[i] = found;
    }
  byName.clear();
  for (u32 g = 0; g < o.dataOff.n; g++)
    if (o.dataSec[g] != Global::NONE && dSecName[g]) {
      bool isComdat = !(g < o.dataSection.n && o.dataSection[g]) && g < o.dataExport.n && o.dataExport[g] == 2;
      bool wr = o.dataSec[g] == Global::DATA || o.dataSec[g] == Global::BSS ||
                o.dataSec[g] == Global::RELRO || o.dataSec[g] == Global::TDATA || o.dataSec[g] == Global::TBSS;
      bool tls = o.dataSec[g] == Global::TDATA || o.dataSec[g] == Global::TBSS;
      u8 fl = (u8)((wr ? 1 : 0) | (tls ? 2 : 0));
      i32 found = isComdat ? -1 : shared(dSecName[g]);
      if (found < 0) {
        found = (i32)cDataSyms.n;
        if (!isComdat)
          shared(dSecName[g]) = found;
        cDataSyms.push(dSecName[g]);
        cDataWrite.push(fl);
        cDataWeakGlob.push(isComdat ? (i32)g : -1);
        if (isComdat)
          nComdat++;
      } else {
        cDataWrite[(u32)found] |= fl;
      }
      dCustomIdx[g] = found;
    }

  bool hasCore[Global::NONE] = {}, hasCustom[Global::NONE] = {}, compactCore[Global::NONE] = {};
  u32 ownCoreData[Global::NONE] = {}, nCompactBuf = 0;
  if (cDataSyms.n) {
    for (u32 g = 0; g < o.dataOff.n; g++)
      if (o.dataSec[g] != Global::NONE)
        (dCustomIdx[g] >= 0 ? hasCustom : hasCore)[o.dataSec[g]] = true;
    for (u32 k = 0; k < Global::NONE; k++)
      if (secIdx[k] && hasCore[k] && hasCustom[k]) {
        compactCore[k] = true;
        if (k != Global::BSS && k != Global::TBSS)
          ownCoreData[k] = nCompactBuf++;
      }
  }

  enum { OWN_RELA_TEXT = 0,
         OWN_RELA_DBG = 1,
         OWN_RELA_DATA = 1 + DS_COUNT,
         OWN_EH_FRAME = OWN_RELA_DATA + 3,
         OWN_RELA_EH,
         OWN_EXCEPT,
         OWN_RELA_EXCEPT,
         OWN_EH_REF,
         OWN_RELA_EH_REF,
         OWN_BASE };
  bool emitBtf = T.elfMachine == EM_BPF;  // emit .BTF + .BTF.ext for libbpf/kernel
  bool filterText = cCodeSyms.n != 0;
  u32 ehPcRel32 = T.elfMachine == EM_X86_64    ? 2u    // R_X86_64_PC32
                  : T.elfMachine == EM_386     ? 2u    // R_386_PC32
                  : T.elfMachine == EM_AARCH64 ? 261u  // R_AARCH64_PREL32
                  : T.elfMachine == EM_RISCV   ? 57u   // R_RISCV_32_PCREL
                  : T.elfMachine == EM_PPC64   ? 26u   // R_PPC64_REL32
                                               : 0u;
  Vec<i32> cLsdaSlot;
  cLsdaSlot.assign(cCodeSyms.n, -1);
  u32 nComdatLsda = 0;
  if (ehPcRel32)
    for (u32 c = 0; c < cCodeSyms.n; c++)
      if (cCodeWeakFn[c] >= 0 && o.funcs[(u32)cCodeWeakFn[c]].ehSites.n)
        cLsdaSlot[c] = (i32)nComdatLsda++;
  u32 ownText = OWN_BASE;
  u32 ownCCode = ownText + (filterText ? 1 : 0);
  u32 ownCRela = ownCCode + cCodeSyms.n;
  u32 ownCData = ownCRela + cCodeSyms.n;
  u32 ownBtf = ownCData + cDataSyms.n;
  u32 ownCDataRela = ownBtf + (emitBtf ? 2 : 0);
  u32 ownGroup = ownCDataRela + cDataSyms.n;
  u32 ownComdatLsda = ownGroup + nComdat;
  u32 ownComdatLsdaRela = ownComdatLsda + nComdatLsda;
  u32 ownCoreBase = ownComdatLsdaRela + nComdatLsda;
  e.owned.resize(ownCoreBase + nCompactBuf);  // sized up front, sections point into it

  Vec<u32> fSecOv;
  Vec<u32> fOffOv;
  fSecOv.assign(o.funcs.n, 0);
  fOffOv.assign(o.funcs.n, 0);
  for (u32 i = 0; i < o.funcs.n; i++)
    fOffOv[i] = o.funcs[i].off;
  // functions keep their places relative to the alignment their loops rely on
  auto place = [&](Vec<u8>& buf, u32 i) {
    const ObjFunc& fn = o.funcs[i];
    u32 align = fn.align ? fn.align : std::max(o.usedAlign, SECT_ALIGN);
    while ((buf.n ^ fn.off) & (align - 1))
      buf.push(o.padByte);
    fOffOv[i] = buf.n;
    buf.resize(buf.n + fn.size);
    if (fn.size)
      memcpy(&buf[fOffOv[i]], &o.text[fn.off], fn.size);
  };
  // the functions in the order of their code
  Vec<u32> inText;
  for (u32 i = 0; i < o.funcs.n; i++)
    if (o.funcs[i].emitted)
      inText.push(i);
  msort(inText, [&](u32 a, u32 b) { return o.funcs[a].off < o.funcs[b].off; });
  if (filterText) {
    // Strip custom-section and COMDAT functions out of .text.
    Vec<u8>& tbuf = e.owned[ownText];
    if (o.startSize)
      for (u32 b = 0; b < o.startSize; b++)
        tbuf.push(o.text[o.startOff + b]);
    for (u32 i : inText)
      if (!fSecName[i])
        place(tbuf, i);
    e.secs[textIdx].data = tbuf.n ? &tbuf : nullptr;
    e.secs[textIdx].size = tbuf.n;
  }
  Vec<u32> cCodeIdx, cCodeGrp;
  Vec<u32> cCodeGrpOwn;
  cCodeGrp.assign(cCodeSyms.n, 0);
  cCodeGrpOwn.assign(cCodeSyms.n, 0);
  u32 nextGrp = 0, next = 0;
  // the members of the custom sections, section by section
  Vec<u32> codeOf, dataOf;
  for (u32 i : inText)
    if (fCustomIdx[i] >= 0)
      codeOf.push(i);
  for (u32 g = 0; g < o.dataOff.n; g++)
    if (dCustomIdx[g] >= 0)
      dataOf.push(g);
  msort(codeOf, [&](u32 a, u32 b) { return fCustomIdx[a] < fCustomIdx[b]; });
  msort(dataOf, [&](u32 a, u32 b) { return dCustomIdx[a] < dCustomIdx[b]; });
  for (u32 c = 0; c < cCodeSyms.n; c++) {
    Vec<u8>& buf = e.owned[ownCCode + c];
    if (cCodeWeakFn[c] >= 0) {
      u32 fi = (u32)cCodeWeakFn[c];
      place(buf, fi);
      next++;
      u32 go = ownGroup + nextGrp++;
      u32 gs = e.section(".group", SHT_GROUP, 0, 0, 0, 4, &e.owned[go]);
      e.secs[gs].entsize = 4;
      cCodeGrp[c] = gs;
      cCodeGrpOwn[c] = go;
      u32 si = e.section(S(cCodeSyms[c]), SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR | SHF_GROUP, 0, buf.n, o.textAlign, &buf);
      cCodeIdx.push(si);
      fSecOv[fi] = si;
      continue;
    }
    u32 first = next;
    for (; next < codeOf.n && fCustomIdx[codeOf[next]] == (i32)c; next++)
      place(buf, codeOf[next]);
    u32 si = e.section(S(cCodeSyms[c]), SHT_PROGBITS, SHF_ALLOC | SHF_EXECINSTR, 0, buf.n, o.textAlign, &buf);
    cCodeIdx.push(si);
    for (; first < next; first++)
      fSecOv[codeOf[first]] = si;
  }

  Vec<u32> dSecOv;
  Vec<u64> dOffOv;
  Vec<u32> cDataIdx, cDataGrp;
  Vec<u32> cDataGrpOwn;
  dSecOv.assign(o.dataOff.n, 0);
  dOffOv.assign(o.dataOff.n, 0);
  for (u32 g = 0; g < o.dataOff.n; g++)
    dOffOv[g] = o.dataOff[g];
  cDataGrp.assign(cDataSyms.n, 0);
  cDataGrpOwn.assign(cDataSyms.n, 0);
  next = 0;
  for (u32 c = 0; c < cDataSyms.n; c++) {
    Vec<u8>& buf = e.owned[ownCData + c];
    u32 first = next;
    u32 secAl = 1;
    bool zero = true;
    u64 bytes = 0;  // of .bss objects alone, which need no buffer
    for (u32 n = next; n < dataOf.n && dCustomIdx[dataOf[n]] == (i32)c; n++)
      zero &= o.dataSec[dataOf[n]] == Global::BSS || o.dataSec[dataOf[n]] == Global::TBSS;
    auto copyGlob = [&](u32 g) {
      u32 al = (o.ir && g < o.ir->globals.n && o.ir->globals[g].align) ? o.ir->globals[g].align : 1;
      if (al > secAl)
        secAl = al;
      u64 sz = o.dataSize[g];
      if (zero) {
        dOffOv[g] = alignUp(bytes, (u64)al);
        bytes = dOffOv[g] + sz;
        return;
      }
      while (buf.n & (al - 1))
        buf.push(0);
      dOffOv[g] = buf.n;
      const Vec<u8>* src = o.dataSec[g] == Global::RODATA  ? &o.rodata
                           : o.dataSec[g] == Global::DATA  ? &o.data
                           : o.dataSec[g] == Global::RELRO ? &o.relro
                           : o.dataSec[g] == Global::TDATA ? &o.tdata
                                                           : nullptr;
      u32 at = buf.n;
      buf.resize(at + (u32)sz);
      if (src && sz)
        memcpy(&buf[at], &(*src)[(u32)o.dataOff[g]], (size_t)sz);
      else if (sz)
        memset(&buf[at], 0, (size_t)sz);
    };
    for (; next < dataOf.n && dCustomIdx[dataOf[next]] == (i32)c; next++)
      copyGlob(dataOf[next]);
    u64 fl = SHF_ALLOC | ((cDataWrite[c] & 1) ? SHF_WRITE : 0) | ((cDataWrite[c] & 2) ? SHF_TLS : 0) |
             (cDataWeakGlob[c] >= 0 ? (u64)SHF_GROUP : 0);
    std::string_view sn = S(cDataSyms[c]);
    u32 sht = zero ? SHT_NOBITS : SHT_PROGBITS;
    if (!zero && (sn == ".init_array" || sn.substr(0, 12) == ".init_array."))
      sht = 14;  // SHT_INIT_ARRAY
    else if (!zero && (sn == ".fini_array" || sn.substr(0, 12) == ".fini_array."))
      sht = 15;  // SHT_FINI_ARRAY
    if (cDataWeakGlob[c] >= 0) {
      u32 go = ownGroup + nextGrp++;
      u32 gs = e.section(".group", SHT_GROUP, 0, 0, 0, 4, &e.owned[go]);
      e.secs[gs].entsize = 4;
      cDataGrp[c] = gs;
      cDataGrpOwn[c] = go;
    }
    u32 si = e.section(S(cDataSyms[c]), sht, fl, 0, zero ? bytes : buf.n, secAl, zero ? nullptr : &buf);
    cDataIdx.push(si);
    for (; first < next; first++)
      dSecOv[dataOf[first]] = si;
  }

  // Clear core data sections that contain only custom-section globals, and
  // compact core sections that share bytes with split custom/COMDAT globals.
  if (cDataSyms.n) {
    for (u32 k = 0; k < Global::NONE; k++) {
      if (!secIdx[k])
        continue;
      if (!hasCore[k]) {
        e.secs[secIdx[k]].data = nullptr;
        e.secs[secIdx[k]].size = 0;
        continue;
      }
      if (!compactCore[k])
        continue;
      Vec<u32> coreG;
      for (u32 g = 0; g < o.dataOff.n; g++)
        if (o.dataSec[g] == k && dCustomIdx[g] < 0)
          coreG.push(g);
      msort(coreG, [&](u32 a, u32 b) { return o.dataOff[a] < o.dataOff[b]; });
      if (k == Global::BSS || k == Global::TBSS) {
        u64 cur = 0;
        for (u32 g : coreG) {
          u32 al = (o.ir && g < o.ir->globals.n && o.ir->globals[g].align) ? o.ir->globals[g].align : 1;
          cur = alignUp(cur, al);
          dOffOv[g] = cur;
          cur += o.dataSize[g];
        }
        e.secs[secIdx[k]].size = cur;
        continue;
      }
      const Vec<u8>& src = k == Global::RODATA ? o.rodata : k == Global::DATA ? o.data
                                                        : k == Global::RELRO  ? o.relro
                                                                              : o.tdata;
      Vec<u8>& buf = e.owned[ownCoreBase + ownCoreData[k]];
      for (u32 g : coreG) {
        u32 al = (o.ir && g < o.ir->globals.n && o.ir->globals[g].align) ? o.ir->globals[g].align : 1;
        while (buf.n & (al - 1))
          buf.push(0);
        dOffOv[g] = buf.n;
        u64 sz = o.dataSize[g];
        appendBytes(buf, src.p + o.dataOff[g], (u32)sz);
      }
      e.secs[secIdx[k]].data = buf.n ? &buf : nullptr;
      e.secs[secIdx[k]].size = buf.n;
    }
  }

  u32 dbgIdx[DS_COUNT] = {};
  for (u32 k = 0; k < dbg.n; k++)
    dbgIdx[k] = e.section(dbg[k].name, SHT_PROGBITS, 0, 0, dbg[k].data.n, 1, &dbg[k].data);
  if (emitBtf) {
    buildBtf(o, T, fSecOv, fOffOv, cCodeSyms, cCodeIdx, dSecOv, dOffOv, cDataSyms, cDataIdx,
             e.owned[ownBtf], e.owned[ownBtf + 1]);
    e.section(".BTF", SHT_PROGBITS, 0, 0, e.owned[ownBtf].n, 4, &e.owned[ownBtf]);
    e.section(".BTF.ext", SHT_PROGBITS, 0, 0, e.owned[ownBtf + 1].n, 4, &e.owned[ownBtf + 1]);
  }
  e.section(".note.GNU-stack", SHT_PROGBITS, 0, 0, 0, 1, nullptr);
  if (T.riscvAttributes.n)
    e.section(".riscv.attributes", SHT_RISCV_ATTRIBUTES, 0, 0, T.riscvAttributes.n, 1, &T.riscvAttributes);

  // section symbols are relocation bases, then labels, data and functions
  u32 textSym = e.local("", STT_SECTION, textIdx, 0, 0);
  u32 secSym[Global::NONE] = {};
  for (u32 k = 0; k < countof(secSym); k++)
    if (secIdx[k])
      secSym[k] = e.local("", STT_SECTION, secIdx[k], 0, 0);
  u32 dbgSym[DS_COUNT] = {};
  for (u32 k = 0; k < dbg.n; k++)
    dbgSym[k] = e.local("", STT_SECTION, dbgIdx[k], 0, 0);
  // section symbols of the custom code and data sections (DWARF relocation bases)
  Vec<u32> cCodeSecSym, cDataSecSym;
  for (u32 c = 0; c < cCodeIdx.n; c++)
    cCodeSecSym.push(e.local("", STT_SECTION, cCodeIdx[c], 0, 0));
  for (u32 c = 0; c < cDataIdx.n; c++)
    cDataSecSym.push(e.local("", STT_SECTION, cDataIdx[c], 0, 0));
  // the custom data section (index into cDataIdx) and output offset of an
  // unfiltered (sect, off) data address, -1 when it is in a core section
  struct DSpan {
    u8 sect;
    u64 off, end, outOff;
    i32 cIdx;
  };
  Vec<DSpan> dSpans;
  if (cDataIdx.n) {
    for (u32 g = 0; g < o.dataOff.n; g++)
      if ((dCustomIdx[g] >= 0 || (o.dataSec[g] != Global::NONE && compactCore[o.dataSec[g]])) && o.dataSize[g])
        dSpans.push(DSpan{o.dataSec[g], o.dataOff[g], o.dataOff[g] + o.dataSize[g], dOffOv[g], dCustomIdx[g]});
    msort(dSpans, [](const DSpan& a, const DSpan& b) {
      return a.sect != b.sect ? a.sect < b.sect : a.off < b.off;
    });
  }
  auto routeData = [&](u8 sect, u64 off, i64& outOff) -> i32 {
    outOff = (i64)off;
    if (!dSpans.n)
      return -1;
    u32 lo = (u32)(std::lower_bound(dSpans.p, dSpans.p + dSpans.n, off, [&](const DSpan& s, u64 v) {
                     return s.sect < sect || (s.sect == sect && s.end <= v);
                   }) -
                   dSpans.p);
    if (lo < dSpans.n && dSpans[lo].sect == sect && off >= dSpans[lo].off && off < dSpans[lo].end) {
      outOff = (i64)(dSpans[lo].outOff + (off - dSpans[lo].off));
      return dSpans[lo].cIdx;
    }
    return -1;
  };
  // Helper to map an unfiltered o.text offset to its output section index and delta.
  struct FSpan {
    u32 off, end, outOff;
    i32 cIdx;
  };
  Vec<FSpan> fSpans;
  if (filterText) {
    if (o.startSize)
      fSpans.push(FSpan{o.startOff, o.startOff + o.startSize, 0, -1});
    for (u32 fi = 0; fi < o.funcs.n; fi++)
      if (o.funcs[fi].emitted)
        fSpans.push(FSpan{o.funcs[fi].off, o.funcs[fi].off + o.funcs[fi].size, fOffOv[fi], fCustomIdx[fi]});
    std::sort(fSpans.p, fSpans.p + fSpans.n, [](const FSpan& a, const FSpan& b) { return a.off < b.off; });
  }
  auto routeCode = [&](u32 off, i32& cIdx, i64& cDelta) {
    cIdx = -1;
    cDelta = 0;
    if (!filterText)
      return;
    u32 lo = (u32)(std::lower_bound(fSpans.p, fSpans.p + fSpans.n, off,
                                    [](const FSpan& s, u32 v) { return s.end <= v; }) -
                   fSpans.p);
    if (lo < fSpans.n && off >= fSpans[lo].off && off < fSpans[lo].end) {
      cIdx = fSpans[lo].cIdx;
      cDelta = (i64)fSpans[lo].outOff - (i64)fSpans[lo].off;
    }
  };

  Vec<Vec<ElfReloc>> perReloc;
  Vec<u32> label;
  perReloc.resize(o.relocs.n);
  label.resize(o.relocs.n);
  for (u32 i = 0; i < o.relocs.n; i++) {
    T.elfRelocs(o.relocs[i], perReloc[i]);
    for (ElfReloc& x : perReloc[i])
      if (x.atLabel && !label[i]) {
        i32 cIdx;
        i64 cDelta;
        routeCode(o.relocs[i].off, cIdx, cDelta);
        StrBuf name;
        name.put(".Lpcrel_hi").putU64(i);
        label[i] = e.local(name.c_str(), STT_NOTYPE, cIdx >= 0 ? cCodeIdx[(u32)cIdx] : textIdx,
                           (u64)((i64)o.relocs[i].off + cDelta), 0);
      }
  }
  // the branches of functions with shortened accesses that cross one
  Vec<ElfBranch> branches;
  Vec<u32> brSym;
  if (relax) {
    Vec<u32> sites;
    for (u32 i = 0; i < o.relocs.n; i++)
      for (const ElfReloc& x : perReloc[i])
        if (x.relax && x.off == o.relocs[i].off)
          sites.push(x.off);
    std::sort(sites.p, sites.p + sites.n);
    auto after = [&](u32 at) { return (u32)(std::lower_bound(sites.p, sites.p + sites.n, at) - sites.p); };
    for (const ObjFunc& fn : o.funcs) {
      if (!fn.emitted || after(fn.off) == after(fn.off + fn.size))
        continue;
      Vec<ElfBranch> all;
      T.elfBranches(o, fn.off, fn.off + fn.size, all);
      for (const ElfBranch& b : all)
        if (after(b.off < b.to ? b.off : b.to) != after(b.off < b.to ? b.to : b.off)) {
          branches.push(b);
          brSym.push(e.local(".Lto", STT_NOTYPE, textIdx, b.to, 0));
        }
    }
  }
  Vec<Pair<u32, u32>> litMap;
  if (filterText) {
    if (e.T.codeMap)
      for (u32 si : cCodeIdx)
        e.local(e.T.codeMap, STT_NOTYPE, si, 0, 0);
    for (u32 off : o.literalWords) {
      i32 cIdx;
      i64 cDelta;
      routeCode(off, cIdx, cDelta);
      litMap.push(makePair(cIdx >= 0 ? cCodeIdx[(u32)cIdx] : textIdx, (u32)((i64)off + cDelta)));
    }
  }
  Vec<EhReloc> ehRelocs, exceptRelocs;
  bool needPers = false;
  Vec<u32> refGlobals;
  Vec<i32> refGlobalSlot;
  refGlobalSlot.assign(o.dataName.n, -1);
  u32 ehWord = e.is64 ? 8u : 4u;
  auto refSlot = [&](u32 gi) -> u32 {
    if (gi < refGlobalSlot.n && refGlobalSlot[gi] >= 0)
      return (needPers ? ehWord : 0u) + (u32)refGlobalSlot[gi] * ehWord;
    u32 idx = refGlobals.n;
    if (gi < refGlobalSlot.n)
      refGlobalSlot[gi] = (i32)idx;
    refGlobals.push(gi);
    return (needPers ? ehWord : 0u) + idx * ehWord;
  };
  u32 ehRefSec = 0, ehRefSym = 0, exceptSec = 0, exceptSym = 0, ehSec = 0;
  Vec<Pair<u32, u32>> lsdaSpan;
  Vec<u32> cLsdaSec, cLsdaSym, nonComdatLsdaOff;
  Vec<::Sym> cLsdaName;
  cLsdaSec.assign(cCodeSyms.n, 0);
  cLsdaSym.assign(cCodeSyms.n, 0);
  cLsdaName.assign(cCodeSyms.n, 0);
  nonComdatLsdaOff.assign(o.funcs.n, 0);
  if ((o.emitEhFrame || anyEhSites) && ehPcRel32) {
    Vec<u8> allExcept;
    buildObjEh(o, T, e.owned[OWN_EH_FRAME], ehRelocs, allExcept, exceptRelocs, &lsdaSpan);
    for (const EhReloc& r : ehRelocs)
      if (r.kind == 2)
        needPers = true;
    for (const EhReloc& r : exceptRelocs)
      if (r.kind == 3)
        refSlot(r.sym);
    if (needPers || refGlobals.n) {
      u32 nSlots = (needPers ? 1u : 0u) + refGlobals.n;
      e.owned[OWN_EH_REF].assign(nSlots * ehWord, 0);
      ehRefSec = e.section(".data.rel.ro.local", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE, 0, e.owned[OWN_EH_REF].n, ehWord,
                           &e.owned[OWN_EH_REF]);
      ehRefSym = e.local("", STT_SECTION, ehRefSec, 0, 0);
    }
    if (allExcept.n) {
      Vec<u8>& coreEx = e.owned[OWN_EXCEPT];
      for (u32 fi = 0; fi < o.funcs.n; fi++) {
        u32 len = lsdaSpan[fi].second;
        if (!len)
          continue;
        u32 srcOff = lsdaSpan[fi].first;
        i32 ci = fCustomIdx[fi];
        if (ci >= 0 && cLsdaSlot[(u32)ci] >= 0) {
          u32 slot = (u32)cLsdaSlot[(u32)ci];
          Vec<u8>& lbuf = e.owned[ownComdatLsda + slot];
          lbuf.resize(len);
          memcpy(lbuf.p, &allExcept[srcOff], len);
          StrBuf sn;
          sn.put(".gcc_except_table.").put(S(o.funcs[fi].name));
          cLsdaName[(u32)ci] = sn.intern();
          u32 ls = e.section(S(cLsdaName[(u32)ci]), SHT_PROGBITS, SHF_ALLOC | SHF_GROUP, 0, lbuf.n, 4, &lbuf);
          cLsdaSec[(u32)ci] = ls;
          cLsdaSym[(u32)ci] = e.local("", STT_SECTION, ls, 0, 0);
        } else {
          while (coreEx.n & 3)
            coreEx.push(0);
          nonComdatLsdaOff[fi] = coreEx.n;
          u32 at = coreEx.n;
          coreEx.resize(at + len);
          memcpy(&coreEx[at], &allExcept[srcOff], len);
        }
      }
      if (coreEx.n) {
        exceptSec = e.section(".gcc_except_table", SHT_PROGBITS, SHF_ALLOC, 0, coreEx.n, 4, &coreEx);
        exceptSym = e.local("", STT_SECTION, exceptSec, 0, 0);
      }
    }
    if (e.owned[OWN_EH_FRAME].n)
      ehSec = e.section(".eh_frame", T.elfMachine == EM_X86_64 ? 0x70000001u : (u32)SHT_PROGBITS, SHF_ALLOC, 0,
                        e.owned[OWN_EH_FRAME].n, ehWord, &e.owned[OWN_EH_FRAME]);
  }
  Vec<u32> funcSym, dataSym;
  addSymbols(e, o, textIdx, secIdx, 0, L0, STB_WEAK, &funcSym, &dataSym, STV_DEFAULT, &fSecOv, &fOffOv, &dSecOv, &dOffOv,
             filterText ? 0u : ~0u, filterText ? &litMap : nullptr);
  // functions and data the code uses that another object defines, one
  // symbol for the declarations of a name
  Vec<u32> undefs;  // by name: its symbol
  for (u32 i = 0; i < o.funcs.n; i++)
    if (o.funcs[i].emitted && o.funcs[i].weak && !o.funcs[i].local)
      internUndef(undefs, o.funcs[i].name, [&]() { return funcSym[i]; });  // uses of a replaceable one
  for (u32 g = 0; g < o.dataSec.n; g++)
    if (o.dataSec[g] != Global::NONE && o.dataExport[g] == 2 && o.dataName[g])
      internUndef(undefs, o.dataName[g], [&]() { return dataSym[g]; });
  auto undefined = [&](u8 skind, u32 sym) {
    bool fn = skind == RS_FUNC || skind == RS_FDESC;
    if (fn ? o.funcs[sym].emitted || funcSym[sym] : skind != RS_DATA || o.dataSec[sym] != Global::NONE || dataSym[sym])
      return;
    ::Sym name = fn ? o.funcs[sym].name : o.dataName[sym];
    (fn ? funcSym : dataSym)[sym] = internUndef(undefs, name, [&]() {
      u8 st = (!fn && sym < o.dataTls.n && o.dataTls[sym]) ? STT_TLS : STT_NOTYPE;
      u8 bind = (fn ? o.funcs[sym].weak : o.dataExport[sym] == 2) ? STB_WEAK : STB_GLOBAL;
      return e.globalIndex(e.globalC(S(name), bind, st, 0, 0, 0));
    });
  };
  for (const Reloc& r : o.relocs)
    undefined(r.skind, r.sym);
  for (const DataReloc& r : o.dataRelocs)
    undefined(r.skind, r.sym);
  // LS_GP is the linker's symbol (ppc64's .TOC.), undefined here
  u32 gpSym = 0;
  for (const Reloc& r : o.relocs)
    if (r.skind == RS_LAYOUT && !gpSym) {
      if (r.sym != LS_GP || !T.gpSym)
        fatal("%s: objects with a startup stub are not supported yet", T.name);
      gpSym = e.globalIndex(e.global(T.gpSym, STB_GLOBAL, STT_NOTYPE, 0, 0, 0));
    }

  auto relaSec = [&](const char* sfx, u32 target, Vec<u8>& data, bool inGroup = false) -> u32 {
    if (!data.n)
      return 0;
    StrBuf name;
    name.put(rel).put(sfx);
    u32 s = e.section(name.c_str(), T.elfRel ? SHT_REL : SHT_RELA, SHF_INFO_LINK | (inGroup ? (u64)SHF_GROUP : 0), 0, data.n, e.is64 ? 8 : 4, &data);
    e.secs[s].info = target;
    e.secs[s].entsize = (e.is64 ? 8 : 4) * (T.elfRel ? 2 : 3);
    return s;
  };
  auto fillGroup = [&](u32 grpSec, u32 grpOwn, u32 sigSym, u32 memSec, u32 relSec, u32 memSec2 = 0, u32 relSec2 = 0) {
    e.secs[grpSec].info = sigSym;
    Out g{Vec<u8>(), e.be, e.is64};
    g.u32_(GRP_COMDAT);
    g.u32_(memSec);
    if (relSec)
      g.u32_(relSec);
    if (memSec2)
      g.u32_(memSec2);
    if (relSec2)
      g.u32_(relSec2);
    e.owned[grpOwn] = std::move(g.b);
    e.secs[grpSec].size = e.owned[grpOwn].n;
  };
  Out rt{Vec<u8>(), e.be, e.is64};
  for (u32 i = 0; i < o.relocs.n; i++) {
    const Reloc& r = o.relocs[i];
    i32 cIdx;
    i64 cDelta;
    routeCode(r.off, cIdx, cDelta);
    Out cTmp{Vec<u8>(), e.be, e.is64};
    if (cIdx >= 0)
      cTmp.b = std::move(e.owned[ownCRela + (u32)cIdx]);
    Out& dstR = cIdx >= 0 ? cTmp : rt;
    Vec<u8>& dstBytes = cIdx >= 0 ? e.owned[ownCCode + (u32)cIdx] : (filterText ? e.owned[ownText] : o.text);
    for (ElfReloc& x : perReloc[i]) {
      if (x.relax) {
        if (relax)
          rela(dstR, T, (u64)((i64)x.off + cDelta), 0, x.type, x.addend, dstBytes, 4);
        continue;
      }
      if (x.atLabel) {
        rela(dstR, T, (u64)((i64)x.off + cDelta), label[i], x.type, 0, dstBytes, 4);
        continue;
      }
      bool fn = r.skind != RS_DATA;
      bool tls = !fn && r.sym < o.dataTls.n && o.dataTls[r.sym];
      bool customD = !fn && (dSecOv[r.sym] != 0 || o.dataSec[r.sym] == Global::NONE || o.dataExport[r.sym] == 2);
      bool own = !fn && (customD || tls || x.named || (T.elfRel && dataSym[r.sym]));
      i64 a = r.addend + x.addend + (fn || own ? 0 : (i64)dOffOv[r.sym]);
      u32 s = r.skind == RS_LAYOUT ? gpSym : fn ? funcSym[r.sym]
                                         : own  ? dataSym[r.sym]
                                                : secSym[o.dataSec[r.sym]];
      rela(dstR, T, (u64)((i64)x.off + cDelta), s, x.type, a, dstBytes, 4);
    }
    if (cIdx >= 0)
      e.owned[ownCRela + (u32)cIdx] = std::move(cTmp.b);
  }
  for (u32 k = 0; k < branches.n; k++)
    rela(rt, T, branches[k].off, brSym[k], branches[k].type, 0, o.text, 4);
  if (branches.n)
    sortRelas(rt);
  e.owned[OWN_RELA_TEXT] = std::move(rt.b);
  relaSec(".text", textIdx, e.owned[OWN_RELA_TEXT]);
  Vec<u32> cCodeRelaSec;
  cCodeRelaSec.assign(cCodeSyms.n, 0);
  for (u32 c = 0; c < cCodeSyms.n; c++)
    cCodeRelaSec[c] = relaSec(S(cCodeSyms[c]), cCodeIdx[c], e.owned[ownCRela + c], cCodeGrp[c] != 0);
  // address words in data (sites inside custom-section globals go to .rela<sec>)
  for (u32 k = 0; k < 3; k++) {
    u8 sect = k == 0 ? Global::DATA : k == 1 ? Global::RELRO
                                             : Global::TDATA;
    Out rd{Vec<u8>(), e.be, e.is64};
    for (const DataReloc& r : o.dataRelocs) {
      if (r.sect != sect)
        continue;
      bool fn = r.skind != RS_DATA;
      bool customD = !fn && (dSecOv[r.sym] != 0 || o.dataSec[r.sym] == Global::NONE || o.dataExport[r.sym] == 2 ||
                             (T.pic && o.dataExport[r.sym]));
      u32 type = r.skind == RS_FDESC ? T.elfFptrWord : T.elfAbsWord;
      u32 s = fn ? funcSym[r.sym] : customD ? dataSym[r.sym]
                                            : secSym[o.dataSec[r.sym]];
      i64 a = r.addend + (fn || customD ? 0 : (i64)dOffOv[r.sym]);
      i64 siteOff = 0;
      i32 sc = routeData(sect, r.off, siteOff);
      if (sc >= 0) {
        Out cr{std::move(e.owned[ownCDataRela + (u32)sc]), e.be, e.is64};
        rela(cr, T, (u64)siteOff, s, type, a, e.owned[ownCData + (u32)sc], T.ptrBits() / 8);
        e.owned[ownCDataRela + (u32)sc] = std::move(cr.b);
        continue;
      }
      Vec<u8>& secBuf = compactCore[sect] ? e.owned[ownCoreBase + ownCoreData[sect]] : k == 0 ? o.data
                                                                                   : k == 1   ? o.relro
                                                                                              : o.tdata;
      rela(rd, T, (u64)siteOff, s, type, a, secBuf, T.ptrBits() / 8);
    }
    e.owned[OWN_RELA_DATA + k] = std::move(rd.b);
    relaSec(k == 0 ? ".data" : k == 1 ? ".data.rel.ro"
                                      : ".tdata",
            secIdx[sect], e.owned[OWN_RELA_DATA + k]);
  }
  for (u32 c = 0; c < cDataIdx.n; c++) {
    u32 rs = relaSec(S(cDataSyms[c]), cDataIdx[c], e.owned[ownCDataRela + c], cDataGrp[c] != 0);
    if (cDataGrp[c])
      fillGroup(cDataGrp[c], cDataGrpOwn[c], dataSym[(u32)cDataWeakGlob[c]], cDataIdx[c], rs);
  }
  for (u32 k = 0; k < dbg.n; k++) {
    Out rd{Vec<u8>(), e.be, e.is64};
    for (DwarfFix& f : dbg[k].fixes) {
      u32 s;
      i64 a = f.addend;
      if (f.target == DS_TEXT) {
        // remap unfiltered .text offsets into filtered .text or custom code sections
        i32 ci;
        i64 cd;
        routeCode((u32)f.addend, ci, cd);
        s = ci >= 0 ? cCodeSecSym[(u32)ci] : textSym;
        a += cd;
      } else if (f.target == DS_TLS) {
        const u32 g = (u32)f.addend;
        s = dataSym[g] ? dataSym[g] : secSym[o.dataSec[g]];
        a = T.elfTlsBias + (dataSym[g] ? 0 : (i64)dOffOv[g]);
      } else if (f.target >= DS_RODATA) {
        u8 sect = (u8)(f.target - DS_RODATA);
        i64 off = 0;
        i32 dc = routeData(sect, (u64)f.addend, off);
        if (dc >= 0) {
          s = cDataSecSym[(u32)dc];
          a = off;
        } else {
          s = secSym[sect];
          a = off;
        }
      } else {
        s = dbgSym[f.target];
      }
      rela(rd, T, f.off, s, f.target == DS_TLS ? T.elfTlsWord : f.size == 4 ? T.elfAbs32
                                                                            : T.elfAbsWord,
           a, dbg[k].data, f.size);
    }
    e.owned[OWN_RELA_DBG + k] = std::move(rd.b);
    relaSec(dbg[k].name, dbgIdx[k], e.owned[OWN_RELA_DBG + k]);
  }
  if (ehRefSec) {
    for (u32 gi : refGlobals)
      undefined(RS_DATA, gi);
    Out rr{Vec<u8>(), e.be, e.is64};
    if (needPers) {
      ::Sym persName = strtab.intern("__gxx_personality_v0");
      u32 pSym = 0;
      for (u32 i = 0; i < o.funcs.n && !pSym; i++)
        if (o.funcs[i].emitted && !o.funcs[i].local && o.funcs[i].name == persName)
          pSym = funcSym[i];
      if (!pSym)
        pSym = internUndef(undefs, persName, [&]() {
          return e.globalIndex(e.global("__gxx_personality_v0", STB_GLOBAL, STT_NOTYPE, 0, 0, 0));
        });
      rela(rr, T, 0, pSym, T.elfAbsWord, 0, e.owned[OWN_EH_REF], ehWord);
    }
    for (u32 i = 0; i < refGlobals.n; i++) {
      u32 off = (needPers ? ehWord : 0u) + i * ehWord;
      u32 gi = refGlobals[i];
      u32 gs = dataSym[gi] ? dataSym[gi] : secSym[o.dataSec[gi]];
      i64 ga = dataSym[gi] ? 0 : (i64)dOffOv[gi];
      rela(rr, T, off, gs, T.elfAbsWord, ga, e.owned[OWN_EH_REF], ehWord);
    }
    e.owned[OWN_RELA_EH_REF] = std::move(rr.b);
    relaSec(".data.rel.ro.local", ehRefSec, e.owned[OWN_RELA_EH_REF]);
  }
  if (exceptRelocs.n) {
    Out rx{Vec<u8>(), e.be, e.is64};
    for (const EhReloc& r : exceptRelocs) {
      u32 fi = (u32)r.addend;
      i32 ci = fCustomIdx[fi];
      u32 relOff = r.off - lsdaSpan[fi].first;
      if (ci >= 0 && cLsdaSlot[(u32)ci] >= 0) {
        u32 slot = (u32)cLsdaSlot[(u32)ci];
        Out crx{std::move(e.owned[ownComdatLsdaRela + slot]), e.be, e.is64};
        rela(crx, T, relOff, ehRefSym, ehPcRel32, (i64)refSlot(r.sym), e.owned[ownComdatLsda + slot], 4);
        e.owned[ownComdatLsdaRela + slot] = std::move(crx.b);
      } else if (exceptSec) {
        rela(rx, T, nonComdatLsdaOff[fi] + relOff, ehRefSym, ehPcRel32, (i64)refSlot(r.sym), e.owned[OWN_EXCEPT], 4);
      }
    }
    if (exceptSec && rx.b.n) {
      e.owned[OWN_RELA_EXCEPT] = std::move(rx.b);
      relaSec(".gcc_except_table", exceptSec, e.owned[OWN_RELA_EXCEPT]);
    }
  }
  for (u32 c = 0; c < cCodeSyms.n; c++) {
    if (!cCodeGrp[c])
      continue;
    u32 lrs = 0;
    if (cLsdaSec[c] && cLsdaSlot[c] >= 0)
      lrs = relaSec(S(cLsdaName[c]), cLsdaSec[c], e.owned[ownComdatLsdaRela + (u32)cLsdaSlot[c]], true);
    fillGroup(cCodeGrp[c], cCodeGrpOwn[c], funcSym[(u32)cCodeWeakFn[c]], cCodeIdx[c], cCodeRelaSec[c], cLsdaSec[c], lrs);
  }
  if (ehSec) {
    Out re{Vec<u8>(), e.be, e.is64};
    for (const EhReloc& r : ehRelocs) {
      if (r.kind == 0) {
        i32 ci;
        i64 cd;
        routeCode(o.funcs[r.sym].off, ci, cd);
        u32 s = ci >= 0 ? cCodeSecSym[(u32)ci] : textSym;
        rela(re, T, r.off, s, ehPcRel32, (i64)o.funcs[r.sym].off + cd, e.owned[OWN_EH_FRAME], 4);
      } else if (r.kind == 1) {
        u32 fi = r.sym;
        i32 ci = fCustomIdx[fi];
        if (ci >= 0 && cLsdaSym[(u32)ci])
          rela(re, T, r.off, cLsdaSym[(u32)ci], ehPcRel32, 0, e.owned[OWN_EH_FRAME], 4);
        else
          rela(re, T, r.off, exceptSym, ehPcRel32, (i64)nonComdatLsdaOff[fi], e.owned[OWN_EH_FRAME], 4);
      } else if (r.kind == 2) {
        rela(re, T, r.off, ehRefSym, ehPcRel32, 0, e.owned[OWN_EH_FRAME], 4);
      }
    }
    e.owned[OWN_RELA_EH] = std::move(re.b);
    relaSec(".eh_frame", ehSec, e.owned[OWN_RELA_EH]);
  }
  e.finish(out, ET_REL, 0, Vec<Seg>());
}

// the hash function of DT_HASH (System V gABI, "Hash Table")
u32 elfHash(const char* s) {
  u32 h = 0;
  for (; *s; s++) {
    h = (h << 4) + (u8)*s;
    u32 g = h & 0xf0000000;
    if (g)
      h ^= g >> 24;
    h &= ~g;
  }
  return h;
}

// default ELF PT_INTERP path on Linux for each target architecture
static const char* defaultElfInterp(const ObjTarget& T) {
  std::string_view tn(T.name ? T.name : "");
  if (tn.size() > 5 && svSub(tn, tn.size() - 5) == "-krnl")
    return "/boot/ld.so";
  switch (T.elfMachine) {
  case EM_X86_64: return T.elf64() ? "/lib64/ld-linux-x86-64.so.2" : "/libx32/ld-linux-x32.so.2";
  case EM_AARCH64: return "/lib/ld-linux-aarch64.so.1";
  case EM_RISCV: {
    static const char* const abis[] = {"/lib/ld-linux-riscv32-ilp32.so.1", "/lib/ld-linux-riscv32-ilp32f.so.1", "/lib/ld-linux-riscv32-ilp32d.so.1"};
    return T.is64 ? "/lib/ld-linux-riscv64-lp64d.so.1" : abis[T.elfFlags >> 1 & 3];
  }
  case EM_386: return "/lib/ld-linux.so.2";
  case EM_PPC: return "/lib/ld.so.1";
  case EM_PPC64: return "/lib64/ld64.so.2";
  case EM_ARM: return "/lib/ld-linux-armhf.so.3";
  case EM_ALPHA: return "/lib/ld-linux.so.2";
  case EM_MIPS: return T.is64 ? "/lib64/ld.so.1" : "/lib/ld.so.1";
  case EM_SPARC:
  case EM_SPARC32PLUS: return "/lib/ld-linux.so.2";
  case EM_SPARCV9: return "/lib64/ld-linux.so.2";
  case EM_68K:
  case EM_PARISC: return "/lib/ld.so.1";
  case EM_SH: return "/lib/ld-linux.so.2";
  case EM_IA_64: return "/lib/ld-linux-ia64.so.2";
  default: return nullptr;
  }
}

static u32 globDatRelocType(const ObjTarget& T) {
  switch (T.elfMachine) {
  case EM_X86_64: return 6;      // R_X86_64_GLOB_DAT
  case EM_AARCH64: return 1025;  // R_AARCH64_GLOB_DAT
  default: return 0;
  }
}

// Dynamic ELF image: shared object (-shared, ET_DYN), PIE executable (-pie, ET_DYN
// with PT_INTERP and DF_1_PIE), or dynamically linked executable (-l, ET_EXEC with
// PT_INTERP). Layout: headers and dynamic tables, code + .plt, read-only data,
// relocated data + .dynamic + .got.plt (PT_GNU_RELRO, ending at a page) and
// writable data + .bss.
void buildElfDynamic(Vec<u8>& out, Obj& o, ObjTarget& T, const ElfDynOpts& opt, bool debug) {
  ElfFile e(T);
  bool isDyn = opt.shared || opt.pie;
  bool hasInterp = !opt.shared, hasPhdr = !opt.shared;
  u64 page = imagePage(o, T.pageSize), base = isDyn ? 0 : alignUp(opt.base, page);
  bool rel = T.elfRel || T.dynRel;
  u32 W = T.elf64() ? 8 : 4, symEnt = T.elf64() ? 24 : 16, relEnt = W * (rel ? 2 : 3);
  const char* interpPath = hasInterp ? (opt.interp ? opt.interp : defaultElfInterp(T)) : nullptr;
  if (hasInterp && !interpPath)
    fatal("target '%s': no default ELF dynamic linker path (use --dynamic-linker)", T.name);
  Vec<u8> interpData;
  if (hasInterp)
    putZStr(interpData, interpPath);

  struct DynSym {
    bool func, undef;
    u32 idx, name;
  };
  Vec<DynSym> dsyms;
  Vec<u8> dynstr;
  dynstr.push((u8)0);
  Vec<u32> neededOffs;
  if (opt.needed)
    for (const char* lib : *opt.needed)
      neededOffs.push(putZStr(dynstr, lib));
  u32 soOff = opt.soname ? putZStr(dynstr, opt.soname) : 0;
  // relSegSym: the local section symbol first (dynamic symbol 1)
  u32 nlocal = 1 + T.relSegSym, segName = T.relSegSym ? putZStr(dynstr, "__text_seg") : 0;
  // MIPS: the data last, in the order of their global GOT entries
  bool mips = (opt.shared || opt.pie) && T.mipsDynamic;
  Vec<u32> dataDyn;
  dataDyn.resize(o.dataOff.n);
  auto funcSyms = [&]() {
    for (u32 i = 0; i < o.funcs.n; i++)
      if (o.funcs[i].emitted && !o.funcs[i].local)
        dsyms.push(DynSym{true, false, i, e.addCName(dynstr, S(o.funcs[i].name))});
  };
  if (mips)
    funcSyms();
  u32 gotsym = dsyms.n + nlocal, ngot = 0;
  for (u32 g = 0; g < o.dataOff.n; g++)
    if (o.dataExport[g] && o.dataSec[g] != Global::NONE) {
      dsyms.push(DynSym{false, false, g, e.addCName(dynstr, S(o.dataName[g]))});
      dataDyn[g] = dsyms.n + nlocal - 1;
      ngot++;
    }
  if (!mips)
    funcSyms();

  // words of undefined functions' addresses -> symbolic relocations
  auto importedFunc = [&](const DataReloc& r) { return o.importWords && r.skind == RS_FUNC && !o.funcs[r.sym].emitted; };
  // undefined external functions -> PLT + .got.plt + .rela.plt (JUMP_SLOT)
  Vec<u32> pltFuncs, undefFnByName;
  Vec<i32> funcPlt;
  funcPlt.assign(o.funcs.n, -1);
  auto markUndefFunc = [&](u8 skind, u32 sym) {
    if ((skind != RS_FUNC && skind != RS_FDESC) || o.funcs[sym].emitted || funcPlt[sym] >= 0)
      return;
    funcPlt[sym] = (i32)(internUndef(undefFnByName, o.funcs[sym].name, [&]() {
                           pltFuncs.push(sym);
                           return pltFuncs.n;
                         }) -
                         1);
  };
  for (const Reloc& r : o.relocs)
    markUndefFunc(r.skind, r.sym);
  for (const DataReloc& r : o.dataRelocs)
    if (!importedFunc(r))
      markUndefFunc(r.skind, r.sym);
  Vec<u32> pltDyn, undefFnDyn, fnDynByName;
  auto undefFnSym = [&](u32 f) {
    return internUndef(fnDynByName, o.funcs[f].name, [&]() {
      dsyms.push(DynSym{true, true, f, e.addCName(dynstr, S(o.funcs[f].name))});
      return dsyms.n + nlocal - 1;
    });
  };
  for (u32 f : pltFuncs)
    pltDyn.push(undefFnSym(f));
  undefFnDyn.assign(o.funcs.n, 0);
  for (const DataReloc& r : o.dataRelocs)
    if (importedFunc(r))
      undefFnDyn[r.sym] = undefFnSym(r.sym);
  u32 jumpSlotType = pltFuncs.n ? pltRelocType(T) : 0;
  if (pltFuncs.n && !jumpSlotType)
    fatal("target '%s': PLT stubs for external functions are not supported yet", T.name);

  // undefined external data -> symbolic relocation in .rela.dyn
  Vec<u32> undefDataDyn, undefDataByName;
  undefDataDyn.assign(o.dataOff.n, 0);
  for (const DataReloc& r : o.dataRelocs) {
    if (r.skind != RS_DATA || o.dataSec[r.sym] != Global::NONE || undefDataDyn[r.sym])
      continue;
    ::Sym nm = o.dataName[r.sym];
    undefDataDyn[r.sym] = internUndef(undefDataByName, nm, [&]() {
      dsyms.push(DynSym{false, true, r.sym, e.addCName(dynstr, S(nm))});
      return dsyms.n + nlocal - 1;
    });
  }

  for (const Reloc& r : o.relocs) {
    if (r.skind == RS_DATA && o.dataSec[r.sym] == Global::NONE)
      fatal("target '%s': direct code reference to undefined external data '%s' is not supported in dynamic ELF",
            T.name, S(o.dataName[r.sym]));
    if (opt.shared && r.skind == RS_DATA && r.sym < o.dataTls.n && o.dataTls[r.sym])
      fatal("target '%s': thread-local storage is not supported in shared objects (-shared)", T.name);
  }

  // the MIPS GOT: its reserved words, then a word per exported datum
  u64 gotOff = 0, gotEnd = 0;
  if (mips) {
    if (o.got < 0 || o.dataSec[(u32)o.got] != Global::RELRO)
      fatal("internal: %s: no GOT", T.name);
    gotOff = o.dataOff[(u32)o.got];
    gotEnd = gotOff + (u64)W * (2 + ngot);
  }
  auto inGot = [&](const DataReloc& r) { return mips && r.sect == Global::RELRO && r.off >= gotOff && r.off < gotEnd; };
  auto isSymbolic = [&](const DataReloc& r) {
    if (r.skind != RS_DATA)
      return importedFunc(r);
    if (o.dataSec[r.sym] == Global::NONE)
      return true;
    return opt.shared && o.dataExport[r.sym];
  };
  // DT_HASH buckets: the smallest prime not below the symbol count
  u32 nsym = dsyms.n + nlocal, nbucket = nsym < 2 ? 2 : nsym;
  for (;; nbucket++) {
    bool prime = true;
    for (u32 d = 2; d * d <= nbucket && prime; d++)
      prime = nbucket % d;
    if (prime)
      break;
  }
  // MIPS: a null relocation first (as BFD), none for the GOT entries
  u32 nrel = mips, nrelative = 0;
  for (const DataReloc& r : o.dataRelocs) {
    if (inGot(r))
      continue;
    bool sym = isSymbolic(r);
    if (!isDyn && !sym)
      continue;
    nrel++;
    if (!sym)
      nrelative++;
  }
  u32 nplt = pltFuncs.n, pltEnt = pltStubSize(T) ? pltStubSize(T) : 16, gotRes = T.elfMachine == EM_RISCV ? 2 : 3;
  u32 slot = T.wordBits() / 8;  // the stubs jump through registers' words
  u64 pltSize = (u64)nplt * pltEnt, gotPltSize = nplt ? (u64)(gotRes + nplt) * slot : 0;
  u64 dtFlags = nplt ? DF_BIND_NOW : 0;
  u64 dtFlags1 = (opt.pie ? DF_1_PIE : 0) | (nplt ? DF_1_NOW : 0);
  bool relCount = nrelative && !T.relSegSym && !mips;
  bool hasPltGot = nplt || T.dynGp || mips;
  u32 ndyn = 6 + neededOffs.n + (opt.soname ? 1 : 0) + (nrel ? 3 : 0) + (relCount ? 1 : 0) + (hasPltGot ? 1 : 0) + (o.initArray >= 0 ? 2 : 0) + (o.finiArray >= 0 ? 2 : 0) +
             (nplt ? 3 : 0) + (dtFlags ? 1 : 0) + (dtFlags1 ? 1 : 0) + (mips ? 6 : 0);

  // headers and tables, the code + .plt, read-only data, relro data ending at a page
  bool hasTls = o.tdata.n || o.tbss;
  u32 ehsize = T.elf64() ? 64 : 52, phsize = T.elf64() ? 56 : 32;
  u32 nph = (hasPhdr ? 1 : 0) + (hasInterp ? 1 : 0) + 6 + (o.rodata.n ? 1 : 0) + (hasTls ? 1 : 0);
  u64 afterPhdr = ehsize + (u64)nph * phsize;
  u64 interpOff = afterPhdr;
  u64 hashOff = alignUp(hasInterp ? interpOff + interpData.n : afterPhdr, 8);
  u64 hashSize = (u64)T.hashEnt * (2 + nbucket + nsym);
  u64 dynsymOff = alignUp(hashOff + hashSize, W), dynstrOff = dynsymOff + (u64)nsym * symEnt;
  u64 relOff = alignUp(dynstrOff + dynstr.n, W), jmpRelOff = relOff + (u64)nrel * relEnt;
  u64 hdrEnd = jmpRelOff + (u64)nplt * relEnt;
  u64 relroAl = sectAlign(o, Global::RELRO);
  u64 bssAl = sectAlign(o, Global::BSS);
  u64 dynSize = (u64)ndyn * 2 * W;
  u64 relroSize = alignUp(alignUp(o.relro.n, 16) + alignUp(dynSize, 16) + alignUp(gotPltSize, 16), relroAl);
  u64 textOff = alignUp(hdrEnd, page);
  u64 pltOff = alignUp(textOff + o.text.n, 16);
  u64 execEnd = nplt ? pltOff + pltSize : textOff + o.text.n;
  u64 roOff = alignUp(execEnd, page);
  u64 relroOff = alignUp(roOff + o.rodata.n, page) + alignUp(relroSize, page) - relroSize;
  u64 dynOff = relroOff + alignUp(o.relro.n, 16);
  u64 gotPltOff = dynOff + alignUp(dynSize, 16);
  u64 dataOff = relroOff + relroSize;
  Layout L;
  L.textVA = base + textOff;
  L.roVA = L.loadVA = base + roOff;
  L.relroVA = base + relroOff;
  L.dataVA = base + dataOff;
  layoutTls(o, L, bssAl);
  u64 pltVA = base + pltOff, dynVA = base + dynOff, gotPltVA = base + gotPltOff;

  for (u32 i = 0; i < o.funcs.n; i++)
    if (funcPlt[i] >= 0)
      o.funcs[i].off = (u32)((pltOff - textOff) + (u64)funcPlt[i] * pltEnt);

  // ET_DYN code must link to the same bytes at any address: no text relocations
  if (isDyn) {
    Vec<u8> text0;
    appendBytes(text0, o.text);
    Layout Lm = L;
    for (u64* va : {&Lm.textVA, &Lm.roVA, &Lm.relroVA, &Lm.dataVA, &Lm.bssVA, &Lm.loadVA, &Lm.tdataVA, &Lm.tbssVA})
      *va += page;
    Vec<DataReloc> savedDR = std::move(o.dataRelocs);
    link(o, T, Lm);
    o.dataRelocs = std::move(savedDR);
    Vec<u8> moved = std::move(o.text);
    o.text = std::move(text0);
    link(o, T, L);
    for (u32 k = 0; k < moved.n; k++)
      if (moved[k] != o.text[k])
        fatal("internal: %s: the code at text offset 0x%x is not position independent", T.name, k);
  } else {
    link(o, T, L);
  }

  Vec<DebugSection> dbg;
  if (debug)
    buildDwarf(o, T, L, dbg);
  enum { OWN_HASH = 0,
         OWN_DYNSYM,
         OWN_REL,
         OWN_JMPREL,
         OWN_PLT,
         OWN_DYN,
         OWN_GOTPLT,
         OWN_DYN_COUNT };
  e.owned.resize(OWN_DYN_COUNT);
  if (hasInterp)
    e.section(".interp", SHT_PROGBITS, SHF_ALLOC, base + interpOff, interpData.n, 1, &interpData);
  u32 hashIdx = e.section(".hash", SHT_HASH, SHF_ALLOC, base + hashOff, hashSize, 8, &e.owned[OWN_HASH]);
  u32 dynsymIdx = e.section(".dynsym", SHT_DYNSYM, SHF_ALLOC, base + dynsymOff, (u64)nsym * symEnt, W, &e.owned[OWN_DYNSYM]);
  u32 dynstrIdx = e.section(".dynstr", SHT_STRTAB, SHF_ALLOC, base + dynstrOff, dynstr.n, 1, &dynstr);
  u32 relIdx = nrel ? e.section(rel ? ".rel.dyn" : ".rela.dyn", rel ? SHT_REL : SHT_RELA, SHF_ALLOC, base + relOff,
                                (u64)nrel * relEnt, W, &e.owned[OWN_REL])
                    : 0;
  u32 jmpRelIdx = nplt ? e.section(rel ? ".rel.plt" : ".rela.plt", rel ? SHT_REL : SHT_RELA, SHF_ALLOC | SHF_INFO_LINK,
                                   base + jmpRelOff, (u64)nplt * relEnt, W, &e.owned[OWN_JMPREL])
                       : 0;
  u32 secIdx[Global::NONE] = {};  // by Global::Sect
  u32 dynIdx = 0;
  u32 textIdx = e.addCoreSections(o, L, 64, secIdx, 2, 0, 0, 0, &dynIdx, dynVA, dynSize, &e.owned[OWN_DYN],
                                  pltVA, pltSize, &e.owned[OWN_PLT], gotPltVA, gotPltSize, &e.owned[OWN_GOTPLT]);
  u32 gotPltSecIdx = nplt ? dynIdx + 1 : 0;
  for (u32 k = 1; k < e.secs.n; k++) {
    e.secs[k].fixed = true;
    e.secs[k].off = e.secs[k].addr - base;
  }
  for (DebugSection& d : dbg)
    e.section(d.name, SHT_PROGBITS, 0, 0, d.data.n, 1, &d.data);
  e.secs[hashIdx].link = dynsymIdx;
  e.secs[hashIdx].entsize = T.hashEnt;
  e.secs[dynsymIdx].link = dynstrIdx;
  e.secs[dynsymIdx].info = nlocal;
  e.secs[dynsymIdx].entsize = symEnt;
  if (relIdx) {
    e.secs[relIdx].link = dynsymIdx;
    e.secs[relIdx].entsize = relEnt;
  }
  if (jmpRelIdx) {
    e.secs[jmpRelIdx].link = dynsymIdx;
    e.secs[jmpRelIdx].info = gotPltSecIdx;
    e.secs[jmpRelIdx].entsize = relEnt;
  }
  e.secs[dynIdx].link = dynstrIdx;
  e.secs[dynIdx].entsize = 2 * W;

  Out sy{Vec<u8>(), e.be, e.is64}, h{Vec<u8>(), e.be, e.is64};
  Vec<u32> bucket, chain;
  bucket.assign(nbucket, 0);
  chain.assign(nsym, 0);
  e.symbol(sy, ElfSym{0, 0, 0, 0, 0});
  if (T.relSegSym)
    e.symbol(sy, ElfSym{segName, STB_LOCAL << 4 | STT_SECTION, textIdx, L.textVA, 0});
  u8 defFuncOther = opt.shared ? STV_PROTECTED : STV_DEFAULT;
  for (u32 k = 0; k < dsyms.n; k++) {
    const DynSym& d = dsyms[k];
    bool tls = !d.func && d.idx < o.dataTls.n && o.dataTls[d.idx];
    bool weak = d.func ? !d.undef && o.funcs[d.idx].weak : d.idx < o.dataExport.n && o.dataExport[d.idx] == 2;
    u8 bind = weak ? STB_WEAK : STB_GLOBAL;
    if (d.undef)
      e.symbol(sy, ElfSym{d.name, (u8)(bind << 4 | (d.func ? STT_FUNC : tls ? STT_TLS
                                                                            : STT_OBJECT)),
                          0, 0, 0});
    else if (d.func)
      e.symbol(sy, ElfSym{d.name, (u8)(bind << 4 | STT_FUNC), textIdx,
                          funcAddr(o, L, d.idx), o.funcs[d.idx].size, (u8)(defFuncOther | o.funcs[d.idx].other)});
    else
      e.symbol(sy, ElfSym{d.name,
                          (u8)(bind << 4 | (tls ? STT_TLS : STT_OBJECT)),
                          secIdx[o.dataSec[d.idx]],
                          tls ? dataAddr(o, L, d.idx) - L.tdataVA : dataAddr(o, L, d.idx), o.dataSize[d.idx]});
    if (!d.undef) {
      u32 b = elfHash((const char*)&dynstr[d.name]) % nbucket;
      chain[k + nlocal] = bucket[b];
      bucket[b] = k + nlocal;
    }
  }
  auto hw = [&](u32 v) { putN(h.b, v, T.hashEnt, h.be); };
  hw(nbucket);
  hw(nsym);
  for (u32 v : bucket)
    hw(v);
  for (u32 v : chain)
    hw(v);

  // PLT stubs, .got.plt, and .rela.plt (JUMP_SLOT)
  Out jr{Vec<u8>(), e.be, e.is64}, gp{Vec<u8>(), e.be, e.is64};
  Vec<u8> pltBytes;
  if (nplt) {
    putN(gp.b, dynVA, slot, e.be);
    gp.b.resize((u32)gotPltSize);
    for (u32 k = 0; k < nplt; k++) {
      u64 slotVA = gotPltVA + (u64)(gotRes + k) * slot;
      emitPltStub(pltBytes, T, pltVA + (u64)k * pltEnt, slotVA);
      jr.word(slotVA);
      jr.word(T.elfRelInfo(pltDyn[k], jumpSlotType));
      if (!rel)
        jr.word(0);
    }
  }

  // RELATIVE ones first (DT_RELACOUNT), their addends the addresses at 0
  // (REL: in the words); then symbolic relocations against .dynsym
  Out rt{Vec<u8>(), e.be, e.is64};
  if (mips) {
    rt.word(0);
    rt.word(0);
    if (!rel)
      rt.word(0);
  }
  u32 gdatType = globDatRelocType(T);
  for (int sym = 0; sym < 2; sym++)
    for (const DataReloc& r : o.dataRelocs) {
      bool isSym = isSymbolic(r);
      if (isSym != (bool)sym || inGot(r) || (!isDyn && !isSym))
        continue;
      u8* p = &(r.sect == Global::RELRO ? o.relro : r.sect == Global::TDATA ? o.tdata
                                                                            : o.data)[(u32)r.off];
      i64 a = isSym ? r.addend : (i64)getN(p, W, T.bigEndian) - (T.relSegSym ? (i64)L.textVA : 0);
      if (isSym)
        setN(p, rel ? (u64)a : 0, W, T.bigEndian);
      bool fn = importedFunc(r), undef = isSym && (fn || o.dataSec[r.sym] == Global::NONE);
      u32 dsymIdx = !isSym ? T.relSegSym : fn  ? undefFnDyn[r.sym]
                                       : undef ? undefDataDyn[r.sym]
                                               : dataDyn[r.sym];
      u32 rtype = !isSym ? T.elfRelative
                  : (gdatType && r.sect == Global::RELRO && !r.addend && undef)
                      ? gdatType
                      : (T.elfDynWord ? T.elfDynWord : T.elfAbsWord);
      rt.word(sectAddr(L, r.sect) + r.off);
      rt.word(T.elfRelInfo(dsymIdx, rtype));
      if (!rel)
        rt.word((u64)a);
    }
  Out dy{Vec<u8>(), e.be, e.is64};
  auto tag = [&](u64 t, u64 v) { dy.word(t); dy.word(v); };
  for (u32 noff : neededOffs)
    tag(DT_NEEDED, noff);
  if (opt.soname)
    tag(DT_SONAME, soOff);
  tag(DT_HASH, base + hashOff);
  tag(DT_STRTAB, base + dynstrOff);
  tag(DT_SYMTAB, base + dynsymOff);
  tag(DT_STRSZ, dynstr.n);
  tag(DT_SYMENT, symEnt);
  if (nrel) {
    tag(rel ? DT_REL : DT_RELA, base + relOff);
    tag(rel ? DT_RELSZ : DT_RELASZ, (u64)nrel * relEnt);
    tag(rel ? DT_RELENT : DT_RELAENT, relEnt);
  }
  if (relCount)
    tag(rel ? DT_RELCOUNT : DT_RELACOUNT, nrelative);
  if (nplt) {
    tag(DT_PLTGOT, gotPltVA);
    tag(DT_PLTRELSZ, (u64)nplt * relEnt);
    tag(DT_PLTREL, rel ? DT_REL : DT_RELA);
    tag(DT_JMPREL, base + jmpRelOff);
  } else if (T.dynGp) {
    tag(DT_PLTGOT, layoutAddr(o, L, LS_GP));
  }
  for (bool fini : {false, true}) {
    i32 g = fini ? o.finiArray : o.initArray;
    if (g < 0)
      continue;
    tag(fini ? DT_FINI_ARRAY : DT_INIT_ARRAY, dataAddr(o, L, (u32)g));
    tag(fini ? DT_FINI_ARRAYSZ : DT_INIT_ARRAYSZ, o.dataSize[(u32)g]);
  }
  if (dtFlags)
    tag(DT_FLAGS, dtFlags);
  if (dtFlags1)
    tag(DT_FLAGS_1, dtFlags1);
  if (mips) {
    u64 gotVA = dataAddr(o, L, (u32)o.got);
    for (u32 g = 0, k = 0; g < o.dataOff.n; g++)
      if (o.dataExport[g] && o.dataSec[g] != Global::NONE) {
        u8* w = &o.relro[(u32)(gotOff + (u64)W * (2 + k++))];
        if (getN(w, W, T.bigEndian) != dataAddr(o, L, g))
          fatal("internal: %s: GOT entry of '%s'", T.name, S(o.dataName[g]));
      }
    if (!nplt && !T.dynGp)
      tag(DT_PLTGOT, gotVA);
    tag(DT_MIPS_RLD_VERSION, 1);
    tag(DT_MIPS_FLAGS, RHF_NOTPOT);
    tag(DT_MIPS_BASE_ADDRESS, 0);
    tag(DT_MIPS_LOCAL_GOTNO, 2);
    tag(DT_MIPS_SYMTABNO, nsym);
    tag(DT_MIPS_GOTSYM, gotsym);
  }
  tag(DT_NULL, 0);
  e.owned[OWN_HASH] = std::move(h.b);
  e.owned[OWN_DYNSYM] = std::move(sy.b);
  e.owned[OWN_REL] = std::move(rt.b);
  e.owned[OWN_JMPREL] = std::move(jr.b);
  e.owned[OWN_PLT] = std::move(pltBytes);
  e.owned[OWN_DYN] = std::move(dy.b);
  e.owned[OWN_GOTPLT] = std::move(gp.b);
  if (e.owned[OWN_HASH].n != hashSize || e.owned[OWN_DYN].n != dynSize || e.owned[OWN_REL].n != (u64)nrel * relEnt ||
      e.owned[OWN_JMPREL].n != (u64)nplt * relEnt || e.owned[OWN_PLT].n != pltSize || e.owned[OWN_GOTPLT].n != gotPltSize)
    fatal("internal: dynamic ELF tables");

  addSymbols(e, o, textIdx, secIdx, L.textVA, L, STB_GLOBAL, nullptr, nullptr, defFuncOther);
  for (const DynSym& d : dsyms)
    if (d.func && d.undef)
      e.globalC(S(o.funcs[d.idx].name), STB_GLOBAL, STT_FUNC, 0, 0, 0);
  Vec<Seg> segs;
  if (hasPhdr)
    segs.push(Seg{PT_PHDR, PF_R, ehsize, base + ehsize, (u64)nph * phsize});
  if (hasInterp)
    segs.push(Seg{PT_INTERP, PF_R, interpOff, base + interpOff, interpData.n});
  segs.push(Seg{PT_LOAD, PF_R, 0, base, hdrEnd});
  segs.push(Seg{PT_LOAD, PF_R | PF_X, textOff, L.textVA, execEnd - textOff});
  if (o.rodata.n)
    segs.push(Seg{PT_LOAD, PF_R, roOff, L.roVA, o.rodata.n});
  u64 fileEnd = o.tdata.n    ? (L.tdataVA - base) + o.tdata.n
                : o.data.n   ? dataOff + o.data.n
                : gotPltSize ? gotPltOff + gotPltSize
                             : dynOff + dynSize;
  segs.push(Seg{PT_LOAD, PF_R | PF_W, relroOff, L.relroVA, fileEnd - relroOff, L.bssVA + o.bss - L.relroVA});
  segs.push(Seg{PT_DYNAMIC, PF_R | PF_W, dynOff, dynVA, dynSize});
  if (hasTls)
    segs.push(Seg{PT_TLS, PF_R, o.tdata.n ? L.tdataVA - base : 0, L.tdataVA, o.tdata.n, L.tlsMemsz, ~0ull, o.tlsAlign});
  segs.push(Seg{PT_GNU_RELRO, PF_R, relroOff, L.relroVA, relroSize});
  segs.push(Seg{PT_GNU_STACK, PF_R | PF_W, 0, 0, 0});
  if (segs.n != nph)
    fatal("internal: dynamic ELF segments");
  for (Seg& s : segs)
    if (s.type == PT_LOAD)
      s.align = page;
  e.finish(out, isDyn ? ET_DYN : ET_EXEC, !opt.shared && o.startSize ? L.textVA + o.startOff : 0, segs);
}

void buildElfShared(Vec<u8>& out, Obj& o, ObjTarget& T, const char* soname, bool debug,
                    const Vec<const char*>* needed) {
  ElfDynOpts opt;
  opt.shared = true;
  opt.soname = soname;
  opt.needed = needed;
  buildElfDynamic(out, o, T, opt, debug);
}

bool writeElfExec(const char* path, Obj& o, ObjTarget& T, u64 base, bool debug) {
  Layout L = T.dataVA ? harvardLayout(o, base, T.dataVA, T.maxAlign ? T.maxAlign : 16) : layoutFile(o, base, imagePage(o, T.pageSize));
  if (T.codeMem)
    checkFits(o, T, L);
  checkDefined(o, T);
  link(o, T, L);
  Vec<u8> img;
  buildElf(img, o, T, L, debug);
  if (T.dos) {
    Vec<u8> exe;
    dosStub(exe);
    appendBytes(exe, img);
    return writeFile(path, exe, true);
  }
  return writeFile(path, img, true);
}

bool writeElfObject(const char* path, Obj& o, ObjTarget& T, bool debug) {
  Vec<u8> img;
  buildElfObject(img, o, T, debug);
  return writeFile(path, img, false);
}

bool writeElfDynamic(const char* path, Obj& o, ObjTarget& T, const ElfDynOpts& opt, bool debug) {
  Vec<u8> img;
  buildElfDynamic(img, o, T, opt, debug);
  return writeFile(path, img, true);
}

bool writeElfShared(const char* path, Obj& o, ObjTarget& T, const char* soname, bool debug,
                    const Vec<const char*>* needed) {
  Vec<u8> img;
  buildElfShared(img, o, T, soname, debug, needed);
  return writeFile(path, img, true);
}

// Linked objects use the same ELF header, symbol and section writer as the compiler.
namespace ldelf {
u32 Image::add(Name name, u32 type, u64 flags, u64 align, u64 entsize) {
  Output& s = sections.add();
  s.name = name;
  s.type = type;
  s.flags = flags;
  s.align = align;
  s.entsize = entsize;
  return sections.n - 1;
}

void Image::write(const Options& opts, u64 entry) {
  struct Machine : ObjTarget {
    u32 dwarfReg(u32 r) override { return r; }
  } target;
  target.elfMachine = EM_X86_64;
  ElfFile e(target);
  Vec<Seg> segs;
  bool headers = opts.shared || !opts.interp.empty();
  if (headers) {
    segs.push(Seg{PT_PHDR, PF_R, 64, 64, 0});
    if (!opts.interp.empty())
      segs.push(Seg{PT_INTERP, PF_R, 0, 0, 0});
    segs.push(Seg{PT_LOAD, PF_R, 0, 0, 4096});
  }
  u64 pos = 4096, end = 0;
  Seg tls{PT_TLS, PF_R, 0, 0, 0}, dyn{PT_DYNAMIC, PF_R | PF_W, 0, 0, 0};
  for (u32 i = 1; i < sections.n; i++) {
    Output& s = sections[i];
    bool zero = s.type == SHT_NOBITS;
    if (!s.size)
      s.size = s.data.n;
    if ((!zero && s.size != s.data.n) || s.size > UINT32_MAX || s.addr + s.size < s.addr)
      fatal("ld: invalid output section size for %.*s: %llu vs %u", (int)s.name.size(), s.name.data(), (unsigned long long)s.size, s.data.n);
    u64 off = pos;
    if (s.size && (s.flags & SHF_ALLOC)) {
      u32 flags = PF_R | ((s.flags & SHF_WRITE) ? PF_W : 0) | ((s.flags & SHF_EXECINSTR) ? PF_X : 0);
      if (s.addr < end || (headers && s.addr < 4096))
        fatal("ld: overlapping ELF sections at %.*s", (int)s.name.size(), s.name.data());
      if (!end || segs.back().flags != flags || (segs.back().mem > segs.back().size && !zero)) {
        off = pos + ((s.addr - pos) & 4095);
        // A file-empty load still needs an offset within the ELF file.
        pos = off;
        segs.push(Seg{PT_LOAD, flags, off, s.addr, 0});
      }
      Seg& seg = segs.back();
      off = seg.off + (s.addr - seg.va);
      end = s.addr + s.size;
      seg.mem = end - seg.va;
      if (!zero) {
        if (off > UINT32_MAX - s.size)
          fatal("ld: ELF image too large");
        pos = off + s.size;
        seg.size = pos - seg.off;
      }
      if (s.flags & SHF_TLS) {
        if (!tls.mem) {
          tls.va = s.addr;
          tls.off = off;
        }
        tls.mem = end - tls.va;
        if (!zero)
          tls.size = tls.mem;
        if (s.align > tls.align)
          tls.align = s.align;
      }
      if (s.type == SHT_DYNAMIC)
        dyn = {PT_DYNAMIC, flags, off, s.addr, s.size, 0, ~0ull, 8};
      if (s.name == ".interp" && !opts.interp.empty())
        segs[1] = {PT_INTERP, PF_R, off, s.addr, s.size};
    }
    e.secs.push(Sec{putZStr(e.shstr, s.name), s.type, s.flags, s.addr, off, s.size, s.link, s.info, s.align, s.entsize,
                    !s.size || (zero && off != segs.back().off) ? nullptr : &s.data, bool(s.flags & SHF_ALLOC)});
  }
  if (dyn.size)
    segs.push(dyn);
  if (tls.mem)
    segs.push(tls);
  if (relroEnd > relroStart) {
    for (const Seg& seg : segs)
      if (seg.type == PT_LOAD && relroStart >= seg.va && relroStart < seg.va + seg.mem) {
        segs.push(Seg{PT_GNU_RELRO, PF_R, seg.off + relroStart - seg.va, relroStart, relroEnd - relroStart, 0, ~0ull, 1});
        break;
      }
  }
  segs.push(Seg{PT_GNU_STACK, PF_R | PF_W, 0, 0, 0});
  if (headers)
    segs[0].size = segs.n * 56;
  if (inputs) {
    auto emit = [&](const Symbol& s) {
      if (s.name.empty() || !s.sec || !s.sec->live || !s.sec->out || s.def != &s)
        return;
      u64 value = address(s) - (s.type == 6 ? tls.va : 0);
      ElfSym sym{putZStr(e.str, s.name), (u8)(s.bind << 4 | s.type), s.sec->out, value, s.size, s.visibility};
      (s.bind ? e.globals : e.locals).push(sym);
    };
    for (auto& obj : inputs->objects)
      if (obj.active && !obj.shared)
        for (auto& s : obj.symbols)
          emit(s);
    for (auto& s : inputs->synthetic)
      emit(s);
  }
  Vec<u8> file;
  e.finish(file, opts.pie || opts.shared ? ET_DYN : ET_EXEC, entry, segs);
  if (!writeFile(opts.output, file, true))
    fatal("ld: cannot write %s", opts.output);
}
}  // namespace ldelf
