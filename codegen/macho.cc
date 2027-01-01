// rivr - Mach-O writer: for arm64 and x86-64 macOS PIE executables with ad-hoc
// SHA-256 code signatures, relocatable objects (-c) and shared libraries (.dylib),
// for 32-bit PowerPC static executables
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include "codegen/link.h"
#include "codegen/arm/arm.h"
#include "codegen/dwarf.h"
#include "codegen/x86/x86.h"
#include <sys/stat.h>

namespace {

enum {
  MH_MAGIC = 0xfeedfaceu,
  MH_MAGIC_64 = 0xfeedfacfu,
  CPU_TYPE_X86_64 = 0x01000007u,
  CPU_SUBTYPE_X86_64_ALL = 3u,
  CPU_TYPE_ARM64 = 0x0100000cu,
  CPU_TYPE_POWERPC = 18u,
  CPU_SUBTYPE_ARM64_ALL = 0u,
  MH_OBJECT = 1u,
  MH_EXECUTE = 2u,
  MH_DYLIB = 6u,
  MH_NOUNDEFS = 0x1u,
  MH_DYLDLINK = 0x4u,
  MH_TWOLEVEL = 0x80u,
  MH_WEAK_DEFINES = 0x8000u,
  MH_NO_REEXPORTED_DYLIBS = 0x100000u,
  MH_PIE = 0x200000u,
  MH_HAS_TLV_DESCRIPTORS = 0x800000u,
};

enum {
  LC_SEGMENT = 0x01u,
  LC_SYMTAB = 0x02u,
  LC_UNIXTHREAD = 0x05u,
  LC_DYSYMTAB = 0x0bu,
  LC_LOAD_DYLIB = 0x0cu,
  LC_ID_DYLIB = 0x0du,
  LC_LOAD_DYLINKER = 0x0eu,
  LC_SEGMENT_64 = 0x19u,
  LC_UUID = 0x1bu,
  LC_CODE_SIGNATURE = 0x1du,
  LC_BUILD_VERSION = 0x32u,
  LC_DYLD_INFO_ONLY = 0x80000022u,
  LC_MAIN = 0x80000028u,
  LC_DYLD_EXPORTS_TRIE = 0x80000033u,
  LC_DYLD_CHAINED_FIXUPS = 0x80000034u,
  SG_READ_ONLY = 0x10u,
};

enum : u32 {
  S_REGULAR = 0x0u,
  S_ZEROFILL = 0x1u,
  S_NON_LAZY_SYMBOL_POINTERS = 0x6u,
  S_MOD_INIT_FUNC_POINTERS = 0x9u,
  S_MOD_TERM_FUNC_POINTERS = 0xau,
  S_INTERPOSING = 0xdu,
  S_THREAD_LOCAL_REGULAR = 0x11u,
  S_THREAD_LOCAL_ZEROFILL = 0x12u,
  S_THREAD_LOCAL_VARIABLES = 0x13u,
  S_ATTR_PURE_INSTRUCTIONS = 0x80000000u,
  S_ATTR_DEBUG = 0x02000000u,
  S_ATTR_NO_DEAD_STRIP = 0x10000000u,
  S_ATTR_SOME_INSTRUCTIONS = 0x00000400u,
};

static const char* const dwarfSectNames[DS_COUNT] = {
    "__debug_abbrev",
    "__debug_info",
    "__debug_loc",
    "__debug_line",
    "__debug_frame",
    "__debug_ranges",
};

enum {
  N_UNDF = 0x00u,
  N_EXT = 0x01u,
  N_ABS = 0x02u,
  N_SECT = 0x0eu,
  N_WEAK_DEF = 0x0080u,
};

enum {
  ARM64_RELOC_UNSIGNED = 0u,
  ARM64_RELOC_BRANCH26 = 2u,
  ARM64_RELOC_PAGE21 = 3u,
  ARM64_RELOC_PAGEOFF12 = 4u,
  ARM64_RELOC_GOT_LOAD_PAGE21 = 5u,
  ARM64_RELOC_GOT_LOAD_PAGEOFF12 = 6u,
  ARM64_RELOC_TLVP_LOAD_PAGE21 = 8u,
  ARM64_RELOC_TLVP_LOAD_PAGEOFF12 = 9u,
  ARM64_RELOC_ADDEND = 10u,
  X86_64_RELOC_UNSIGNED = 0u,
  X86_64_RELOC_SIGNED = 1u,
  X86_64_RELOC_BRANCH = 2u,
  X86_64_RELOC_GOT_LOAD = 3u,
  X86_64_RELOC_GOT = 4u,
  X86_64_RELOC_SIGNED_1 = 6u,
  X86_64_RELOC_SIGNED_2 = 7u,
  X86_64_RELOC_SIGNED_4 = 8u,
  X86_64_RELOC_TLV = 9u,
};

// Self-contained SHA-256 (FIPS 180-4) for ad-hoc LC_CODE_SIGNATURE and LC_UUID
RIVR_NOINLINE void sha256(const u8* data, size_t len, u8 out[32]) {
  static const u32 K[64] = {
      0x428a2f98,
      0x71374491,
      0xb5c0fbcf,
      0xe9b5dba5,
      0x3956c25b,
      0x59f111f1,
      0x923f82a4,
      0xab1c5ed5,
      0xd807aa98,
      0x12835b01,
      0x243185be,
      0x550c7dc3,
      0x72be5d74,
      0x80deb1fe,
      0x9bdc06a7,
      0xc19bf174,
      0xe49b69c1,
      0xefbe4786,
      0x0fc19dc6,
      0x240ca1cc,
      0x2de92c6f,
      0x4a7484aa,
      0x5cb0a9dc,
      0x76f988da,
      0x983e5152,
      0xa831c66d,
      0xb00327c8,
      0xbf597fc7,
      0xc6e00bf3,
      0xd5a79147,
      0x06ca6351,
      0x14292967,
      0x27b70a85,
      0x2e1b2138,
      0x4d2c6dfc,
      0x53380d13,
      0x650a7354,
      0x766a0abb,
      0x81c2c92e,
      0x92722c85,
      0xa2bfe8a1,
      0xa81a664b,
      0xc24b8b70,
      0xc76c51a3,
      0xd192e819,
      0xd6990624,
      0xf40e3585,
      0x106aa070,
      0x19a4c116,
      0x1e376c08,
      0x2748774c,
      0x34b0bcb5,
      0x391c0cb3,
      0x4ed8aa4a,
      0x5b9cca4f,
      0x682e6ff3,
      0x748f82ee,
      0x78a5636f,
      0x84c87814,
      0x8cc70208,
      0x90befffa,
      0xa4506ceb,
      0xbef9a3f7,
      0xc67178f2,
  };
  u32 h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  auto rotr = [](u32 x, u32 n) { return (x >> n) | (x << (32 - n)); };
  auto block = [&](const u8* b) {
    u32 w[64];
    for (u32 i = 0; i < 16; i++)
      w[i] = (u32)b[4 * i] << 24 | (u32)b[4 * i + 1] << 16 | (u32)b[4 * i + 2] << 8 | b[4 * i + 3];
    for (u32 i = 16; i < 64; i++) {
      u32 s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      u32 s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    u32 a = h[0], b0 = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
    for (u32 i = 0; i < 64; i++) {
      u32 s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
      u32 ch = (e & f) ^ (~e & g);
      u32 t1 = k + s1 + ch + K[i] + w[i];
      u32 s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
      u32 maj = (a & b0) ^ (a & c) ^ (b0 & c);
      u32 t2 = s0 + maj;
      k = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b0;
      b0 = a;
      a = t1 + t2;
    }
    h[0] += a;
    h[1] += b0;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += k;
  };
  size_t off = 0;
  for (; off + 64 <= len; off += 64)
    block(data + off);
  u8 tail[128] = {};
  size_t rem = len - off;
  if (rem)
    memcpy(tail, data + off, rem);
  tail[rem] = 0x80;
  size_t pad = rem < 56 ? 64 : 128;
  u64 bits = (u64)len * 8;
  for (int i = 0; i < 8; i++)
    tail[pad - 1 - i] = (u8)(bits >> (8 * i));
  block(tail);
  if (pad == 128)
    block(tail + 64);
  for (u32 i = 0; i < 8; i++) {
    out[4 * i] = (u8)(h[i] >> 24);
    out[4 * i + 1] = (u8)(h[i] >> 16);
    out[4 * i + 2] = (u8)(h[i] >> 8);
    out[4 * i + 3] = (u8)h[i];
  }
}

inline void put16le(Vec<u8>& b, u16 v) { put16(b, v); }
inline void put32le(Vec<u8>& b, u32 v) { put32(b, v); }
inline void put64le(Vec<u8>& b, u64 v) { put64(b, v); }
RIVR_NOINLINE void put32be(Vec<u8>& b, u32 v) { putN(b, v, 4, true); }
RIVR_NOINLINE void put64be(Vec<u8>& b, u64 v) { putN(b, v, 8, true); }

RIVR_NOINLINE void putName16(Vec<u8>& b, const char* s) {
  u8 buf[16] = {};
  for (u32 i = 0; i < 16 && s[i]; i++)
    buf[i] = (u8)s[i];
  appendBytes(b, buf, 16);
}

u32 alignPow2(u64 al) {
  u32 p = 0;
  while ((1ull << p) < al)
    p++;
  return p;
}

struct MachoAligns {
  u64 text, ro, relro, data, dataSec, bss;
};

MachoAligns machoAligns(const Obj& o) {
  u64 relro = sectAlign(o, Global::RELRO), data = sectAlign(o, Global::DATA);
  return {std::max<u64>(o.textAlign, 16), sectAlign(o, Global::RODATA), relro, data, std::max(relro, data),
          sectAlign(o, Global::BSS)};
}

// dyld moves an image by pages
u64 machoPage(const Obj& o, const ObjTarget& T) {
  if (imagePage(o, T.pageSize) > T.pageSize)
    fatal("%s: data aligned to more than a page of %llu bytes", T.name, (unsigned long long)T.pageSize);
  return T.pageSize;
}

RIVR_NOINLINE void mergeMachoData(const Obj& o, Vec<u8>& dataBuf, u64 dataOff) {
  if (o.relro.n)
    appendBytes(dataBuf, o.relro.p, o.relro.n);
  if (o.data.n) {
    padTo(dataBuf, dataOff);
    appendBytes(dataBuf, o.data.p, o.data.n);
  }
}

// the descriptors of the thread-local variables behind end in the data segment and
// what the variables start with; in an image their places in it, dyld's part in objects
constexpr u32 TLV_SIZE = 24;
constexpr const char* TLV_FUNCTION = "_tlv_bootstrap";

u64 layoutTlv(const Obj& o, Layout& L, u64 end) {
  if (!o.tlvs.n)
    return end;
  L.tlvVA = alignUp(end, 8);
  L.tdataVA = alignUp(L.tlvVA + o.tlvs.n * TLV_SIZE, o.tlsAlign);
  L.tbssVA = L.tdataVA + alignUp(o.tdata.n, o.tlsAlign);
  return L.tbssVA + o.tbss;
}

void putTlvs(const Obj& o, const Layout& L, Vec<u8>& dataBuf, bool image) {
  if (!o.tlvs.n)
    return;
  padTo(dataBuf, L.tlvVA - L.relroVA);
  for (u32 g : o.tlvs) {
    put64le(dataBuf, 0);
    put64le(dataBuf, 0);
    put64le(dataBuf, image ? dataAddr(o, L, g) - L.tdataVA : 0);
  }
  if (o.tdata.n) {
    padTo(dataBuf, L.tdataVA - L.relroVA);
    appendBytes(dataBuf, o.tdata.p, o.tdata.n);
  }
}

struct NList {
  u32 strx;
  u8 type, sect;
  u16 desc;
  u64 value;
};

RIVR_NOINLINE void emitNLists(Vec<u8>& b, const Vec<NList>& list, bool be, bool is64) {
  for (const NList& s : list) {
    putN(b, s.strx, 4, be);
    b.push(s.type);
    b.push(s.sect);
    putN(b, s.desc, 2, be);
    putN(b, s.value, is64 ? 8 : 4, be);
  }
}

// the number of the section a Global::Sect is in, 0 if there is none
struct SectNos {
  u8 of[Global::INITS + 1] = {}, n = 1;  // 1 is the code's
  void add(bool there, u8 sect) { of[sect] = there ? ++n : 0; }
};

static void buildMachoNLists(const Obj& o, ObjTarget& T, const Layout& L, const SectNos& sects, bool synthAnon, Vec<u8>& strtab, Vec<NList>& locals, Vec<NList>& extdefs,
                             const OwnSections& own = OwnSections(), Vec<u32>* funcSym = nullptr, Vec<u32>* dataSym = nullptr) {
  strtab.push((u8)0);
  if (funcSym)
    funcSym->assign(o.funcs.n, ~0u);
  if (dataSym)
    dataSym->assign(o.dataSec.n, ~0u);
  auto emit = [&](u32 nm, u8 sc, u64 addr, const OwnSpan* x, bool ext, bool weak, Vec<u32>* map, u32 idx) {
    if (x) {
      sc = (u8)own.secs[x->sect].number;
      addr = own.secs[x->sect].va + x->at;
    }
    u32 tag = ext ? (0x40000000u | extdefs.n) : locals.n;
    (ext ? extdefs : locals).push(NList{nm, (u8)(ext ? (N_SECT | N_EXT) : N_SECT), sc, (u16)(ext && weak ? N_WEAK_DEF : 0), addr});
    if (map)
      (*map)[idx] = tag;
  };
  for (u32 i = 0; i < o.funcs.n; i++)
    if (o.funcs[i].emitted)
      emit(putSymName(strtab, T, S(o.funcs[i].name)), 1, L.textVA + o.funcs[i].off, own.func(i), !o.funcs[i].local, o.funcs[i].weak, funcSym, i);
  for (u32 i = 0; i < o.dataSec.n; i++) {
    u8 sec = o.dataSec[i];
    if (sec == Global::NONE || (!synthAnon && !o.dataName[i]))
      continue;
    u8 sc = sects.of[sec];
    if (!sc)
      continue;
    u32 nm;
    if (o.dataName[i])
      nm = putSymName(strtab, T, S(o.dataName[i]));
    else {
      char buf[32];
      snprintf(buf, sizeof buf, "L_g%u", i);
      nm = putZStr(strtab, buf);
    }
    emit(nm, sc, sectAddr(L, sec) + o.dataOff[i], own.global(i), o.dataExport[i] && o.dataName[i], o.dataExport[i] == 2, dataSym, i);
  }
}

RIVR_NOINLINE void putSymTable(Vec<u8>& img, u32 symOff, const Vec<NList>& locals, const Vec<NList>& extdefs,
                               const Vec<u8>& strtab, const Vec<NList>* undefs = nullptr) {
  padTo(img, symOff);
  emitNLists(img, locals, false, true);
  emitNLists(img, extdefs, false, true);
  if (undefs)
    emitNLists(img, *undefs, false, true);
  appendBytes(img, strtab.p, strtab.n);
}

struct MachSec {
  const char *sect, *seg;
  u64 addr, size;
  u32 offset, align, reloff, nreloc, flags;
};

// the sections of putTlvs and the zeroed variables' in a data segment from file offset off on
void tlvSections(const Obj& o, const Layout& L, u32 off, Vec<MachSec>& secs) {
  auto at = [&](u64 va) { return (u32)(off + (va - L.relroVA)); };
  const u32 al = alignPow2(o.tlsAlign);
  if (o.tlvs.n)
    secs.push(MachSec{"__thread_vars", "__DATA", L.tlvVA, o.tlvs.n * TLV_SIZE, at(L.tlvVA), 3, 0, 0, S_THREAD_LOCAL_VARIABLES});
  if (o.tdata.n)
    secs.push(MachSec{"__thread_data", "__DATA", L.tdataVA, o.tdata.n, at(L.tdataVA), al, 0, 0, S_THREAD_LOCAL_REGULAR});
  if (o.tbss)
    secs.push(MachSec{"__thread_bss", "__DATA", L.tbssVA, o.tbss, 0, al, 0, 0, S_THREAD_LOCAL_ZEROFILL});
}

RIVR_NOINLINE u64 appendDwarfSecs(const Vec<DebugSection>& dsecs, u64 va, u64 fileOff, Vec<MachSec>& out) {
  u64 raw = 0;
  for (u32 k = 0; k < dsecs.n; k++)
    if (dsecs[k].data.n) {
      out.push(MachSec{dwarfSectNames[k], "__DWARF", va + raw, dsecs[k].data.n, (u32)(fileOff + raw), 0, 0, 0, S_ATTR_DEBUG});
      raw += dsecs[k].data.n;
    }
  return raw;
}

RIVR_NOINLINE void putSegment(Vec<u8>& b, const char* name, u64 vmaddr, u64 vmsize, u64 fileoff, u64 filesize, u32 maxprot, u32 initprot,
                              const Vec<MachSec>& secs, bool be = false, bool is64 = true, u32 flags = 0) {
  u32 w = is64 ? 8 : 4;
  putN(b, is64 ? LC_SEGMENT_64 : LC_SEGMENT, 4, be);
  putN(b, (is64 ? 72u : 56u) + secs.n * (is64 ? 80u : 68u), 4, be);
  putName16(b, name);
  for (u64 v : {vmaddr, vmsize, fileoff, filesize})
    putN(b, v, w, be);
  for (u32 v : {maxprot, initprot, secs.n, flags})
    putN(b, v, 4, be);
  for (const MachSec& s : secs) {
    putName16(b, s.sect);
    putName16(b, s.seg);
    putN(b, s.addr, w, be);
    putN(b, s.size, w, be);
    for (u32 v : {s.offset, s.align, s.reloff, s.nreloc, s.flags, 0u, 0u})
      putN(b, v, 4, be);
    if (is64)
      putN(b, 0, 4, be);
  }
}

RIVR_NOINLINE void putMachHdr(Vec<u8>& b, bool x64, u32 filetype, u32 ncmds, u32 cmdsSize, u32 flags) {
  u32 w[] = {MH_MAGIC_64, x64 ? CPU_TYPE_X86_64 : CPU_TYPE_ARM64,
             x64 ? CPU_SUBTYPE_X86_64_ALL : CPU_SUBTYPE_ARM64_ALL,
             filetype, ncmds, cmdsSize, flags, 0};
  putWords(b, w);
}

RIVR_NOINLINE void putSymtabs(Vec<u8>& b, u32 symOff, u32 nLocals, u32 nExt, u32 strOff, u32 strSz, u32 nUndef = 0) {
  u32 nsyms = nLocals + nExt + nUndef;
  u32 w[] = {LC_SYMTAB, 24, symOff, nsyms, strOff, strSz,
             LC_DYSYMTAB, 80, 0, nLocals, nLocals, nExt, nLocals + nExt, nUndef,
             0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  putWords(b, w);
}

RIVR_NOINLINE void putBuildVersion(Vec<u8>& b, u32 ver) {
  u32 w[] = {LC_BUILD_VERSION, 24, 1, ver, ver, 0};
  putWords(b, w);
}

// The shared libraries of the functions that system calls name ("path!function")
// and of undefined symbols, for dyld (Mac OS X ABI Mach-O File Format Reference)
struct MachoImports {
  static constexpr u32 ANY = 0xfe;  // the ordinal of a symbol of any library (flat lookup)
  struct Import {
    std::string_view name;
    u32 lib;  // its library's ordinal, from 1 on
  };
  // a data word with the symbol's address
  struct Word {
    u64 va;
    u32 sym;
    i64 addend;
  };
  Vec<std::string_view> libs;
  Vec<Import> syms;  // in the order of their address words
  Vec<Word> words;   // besides these
  Vec<u32> undef;    // by name, the place in syms + 1 of an undefined symbol

  u32 addUndef(::Sym name) {
    if (name >= undef.n)
      undef.resize(name + 1);
    if (!undef[name]) {
      syms.push(Import{S(name), libs.n > 1 ? ANY : 1});
      undef[name] = syms.n;
    }
    return undef[name] - 1;
  }
  void add(std::string_view n) {
    size_t bang = n.find('!');
    std::string_view lib = svSub(n, 0, bang);
    u32 k = 0;
    while (k < libs.n && libs[k] != lib)
      k++;
    if (k == libs.n)
      libs.push(lib);
    if (k >= 253)  // an ordinal is a byte, the last ones have other meanings
      fatal("functions of more than 253 libraries");
    syms.push(Import{svSub(n, bang + 1), k + 1});
  }
  // the functions the code calls, their words of size bytes from at on
  void addCalled(Obj& o, u32 at, u32 size) {
    Vec<u8> used;
    used.resize(o.imports.n);
    for (const Reloc& r : o.relocs)
      if (r.skind == RS_IMPORT && r.sym < o.imports.n)
        used[r.sym] = 1;
    o.iatSlot.resize(o.imports.n + 1);
    for (u32 i = 0; i < o.imports.n; i++)
      if (used[i]) {
        o.iatSlot[i] = at + syms.n * size;
        add(S(o.imports[i]));
      }
  }
};
u32 putImportName(Vec<u8>& b, std::string_view n) {
  u32 at = b.n;
  b.push((u8)'_');
  appendBytes(b, (const u8*)n.data(), n.size());
  b.push((u8)0);
  return at;
}

static bool writableData(const Obj& o, const Layout& L, u64 va) { return !o.relro.n || va >= L.dataVA; }

// binding opcodes of the imports' address words, sorted by symbol
void buildBindOps(Vec<u8>& out, const Obj& o, const Layout& L, const MachoImports& imp, u32 constSeg, u32 dataSeg) {
  if (!imp.words.n)
    return;
  out.push((u8)0x51);  // BIND_OPCODE_SET_TYPE_IMM | BIND_TYPE_POINTER
  u32 sym = ~0u;
  i64 addend = 0;
  for (const MachoImports::Word& w : imp.words) {
    if (w.sym != sym) {
      const MachoImports::Import& i = imp.syms[sym = w.sym];
      if (i.lib == MachoImports::ANY) {
        out.push((u8)0x3e);  // BIND_OPCODE_SET_DYLIB_SPECIAL_IMM | BIND_SPECIAL_DYLIB_FLAT_LOOKUP
      } else {
        out.push((u8)0x20);  // BIND_OPCODE_SET_DYLIB_ORDINAL_ULEB
        putULEB(out, i.lib);
      }
      out.push((u8)0x40);  // BIND_OPCODE_SET_SYMBOL_TRAILING_FLAGS_IMM
      putImportName(out, i.name);
    }
    if (w.addend != addend) {
      out.push((u8)0x60);  // BIND_OPCODE_SET_ADDEND_SLEB
      putSLEB(out, addend = w.addend);
    }
    bool data = writableData(o, L, w.va);
    out.push((u8)(0x70 | (data ? dataSeg : constSeg)));  // BIND_OPCODE_SET_SEGMENT_AND_OFFSET_ULEB
    putULEB(out, w.va - (data ? L.dataVA : L.relroVA));
    out.push((u8)0x90);  // BIND_OPCODE_DO_BIND
  }
  out.push((u8)0);
  while (out.n % 8)
    out.push((u8)0);
}

// a word with an undefined symbol's address
bool importWord(const Obj& o, const DataReloc& r) {
  return r.skind == RS_DATA ? o.dataSec[r.sym] == Global::NONE : o.importWords && r.skind == RS_FUNC && !o.funcs[r.sym].emitted;
}

// Rebase opcodes for LC_DYLD_INFO_ONLY (compatible with macOS 10.14+ x86-64 dyld)
void buildRebaseOps(Vec<u8>& out, const Obj& o, const Layout& L, u32 constSeg, u32 dataSeg) {
  struct Off {
    u64 off;
    u32 seg;
  };
  Vec<Off> offs;
  for (const DataReloc& r : o.dataRelocs) {
    if (importWord(o, r))
      continue;
    u64 secVA = sectAddr(L, r.sect);
    bool data = writableData(o, L, secVA);
    offs.push(Off{secVA - (data ? L.dataVA : L.relroVA) + r.off, data ? dataSeg : constSeg});
  }
  if (o.ehSyms >= 0)
    offs.push(Off{(u64)o.ehSyms, constSeg});
  if (!offs.n)
    return;
  msort(offs, [](const Off& a, const Off& b) { return a.seg < b.seg || (a.seg == b.seg && a.off < b.off); });
  out.push((u8)0x11);                          // REBASE_OPCODE_SET_TYPE_IMM | REBASE_TYPE_POINTER
  out.push((u8)(0x20 | (offs[0].seg & 0xf)));  // REBASE_OPCODE_SET_SEGMENT_AND_OFFSET_ULEB
  putULEB(out, offs[0].off);
  u32 run = 1;
  for (u32 i = 1; i <= offs.n; i++) {
    if (i < offs.n && offs[i].seg == offs[i - 1].seg && offs[i].off == offs[i - 1].off + 8) {
      run++;
      continue;
    }
    if (run <= 15) {
      out.push((u8)(0x50 | run));  // REBASE_OPCODE_DO_REBASE_IMM_TIMES
    } else {
      out.push((u8)0x60);  // REBASE_OPCODE_DO_REBASE_ULEB_TIMES
      putULEB(out, run);
    }
    if (i < offs.n) {
      out.push((u8)(0x20 | (offs[i].seg & 0xf)));  // REBASE_OPCODE_SET_SEGMENT_AND_OFFSET_ULEB
      putULEB(out, offs[i].off);
      run = 1;
    }
  }
  out.push((u8)0x00);  // REBASE_OPCODE_DONE
  while (out.n % 8)
    out.push((u8)0);
}

RIVR_NOINLINE void emitNamedCmd(Vec<u8>& b, u32 cmd, std::initializer_list<u32> head, std::string_view name, u32 align, bool be) {
  u32 at = b.n, sz = (u32)alignUp(8 + (u32)head.size() * 4 + name.size() + 1, align);
  putN(b, cmd, 4, be);
  putN(b, sz, 4, be);
  for (u32 v : head)
    putN(b, v, 4, be);
  appendBytes(b, (const u8*)name.data(), (u32)name.size());
  padTo(b, at + sz);
}

void putDylibCmd(Vec<u8>& b, u32 cmd, std::string_view name, u32 curVer, u32 compatVer) {
  emitNamedCmd(b, cmd, {24, 2, curVer, compatVer}, name, 8, false);
}

// Prefix trie for LC_DYLD_EXPORTS_TRIE (sorted exports)
struct ExportSym {
  u32 nameOff, nameLen;
  u64 off;
};

struct TrieEdge {
  u32 off, len, child;
};

struct TrieNode {
  static constexpr bool relocatable = true;
  bool terminal = false;
  u64 off = 0;
  Vec<TrieEdge> edges;
  u32 fileOff = 0;
};

void buildExportsTrie(Vec<u8>& out, const Vec<u8>& names, const Vec<ExportSym>& syms) {
  if (!syms.n) {
    for (int i = 0; i < 8; i++)
      out.push((u8)0);
    return;
  }
  Vec<TrieNode> nodes;
  nodes.add();
  for (const ExportSym& s : syms) {
    u32 cur = 0, remOff = s.nameOff, remLen = s.nameLen;
    while (remLen) {
      bool matched = false;
      for (u32 ei = 0; ei < nodes[cur].edges.n; ei++) {
        TrieEdge orig = nodes[cur].edges[ei];
        u32 p = 0;
        while (p < orig.len && p < remLen && names[orig.off + p] == names[remOff + p])
          p++;
        if (p == 0)
          continue;
        if (p == orig.len) {
          cur = orig.child;
          remOff += p;
          remLen -= p;
          matched = true;
          break;
        }
        // split edge at p
        u32 mid = nodes.n;
        nodes.add();
        nodes[mid].edges.push(TrieEdge{orig.off + p, orig.len - p, orig.child});
        nodes[cur].edges[ei].len = p;
        nodes[cur].edges[ei].child = mid;
        cur = mid;
        remOff += p;
        remLen -= p;
        matched = true;
        break;
      }
      if (!matched) {
        u32 nxt = nodes.n;
        nodes.add();
        nodes[cur].edges.push(TrieEdge{remOff, remLen, nxt});
        cur = nxt;
        remLen = 0;
      }
    }
    nodes[cur].terminal = true;
    nodes[cur].off = s.off;
  }
  // Fixpoint ULEB128 layout
  Vec<u8> buf;
  for (int iter = 0; iter < 16; iter++) {
    bool changed = false;
    buf.clear();
    for (u32 i = 0; i < nodes.n; i++) {
      if (nodes[i].fileOff != buf.n) {
        nodes[i].fileOff = buf.n;
        changed = true;
      }
      if (nodes[i].terminal) {
        Vec<u8> term;
        putULEB(term, 0);  // flags = EXPORT_SYMBOL_FLAGS_KIND_REGULAR
        putULEB(term, nodes[i].off);
        putULEB(buf, term.n);
        appendBytes(buf, term.p, term.n);
      } else {
        buf.push((u8)0);
      }
      buf.push((u8)nodes[i].edges.n);
      for (const TrieEdge& e : nodes[i].edges) {
        appendBytes(buf, names.p + e.off, e.len);
        buf.push((u8)0);
        putULEB(buf, nodes[e.child].fileOff);
      }
    }
    if (!changed)
      break;
  }
  appendBytes(out, buf.p, buf.n);
  while (out.n % 8)
    out.push((u8)0);
}

// Encodes DYLD_CHAINED_PTR_64_OFFSET fixups in __DATA_CONST and __DATA.
void buildChainedFixups(Vec<u8>& out, Vec<u8>& dataBuf, const Obj& o, const Layout& L, u64 base, u32 segCount, u32 constSeg,
                        u32 dataSeg, const MachoImports& imp, u64 ehSymsTarget = 0) {
  struct Fix {
    u64 bufOff, off, target;
    u32 seg;
    bool bind;
  };
  Vec<Fix> fixes;
  auto add = [&](u64 va, u64 off, u64 target, bool bind) {
    bool data = writableData(o, L, va);
    fixes.push(Fix{va - L.relroVA + off, va - (data ? L.dataVA : L.relroVA) + off, target, data ? dataSeg : constSeg, bind});
  };
  for (const DataReloc& r : o.dataRelocs) {
    if (importWord(o, r))
      continue;
    u64 secVA = sectAddr(L, r.sect);
    u64 S = symAddr(o, L, r.skind, r.sym) + r.addend;
    add(secVA, r.off, S - base, false);
  }
  if (o.ehSyms >= 0)
    fixes.push(Fix{(u64)o.ehSyms, (u64)o.ehSyms, ehSymsTarget, constSeg, false});
  for (const MachoImports::Word& w : imp.words) {
    if (w.addend < 0 || w.addend > 255)
      fatal("'%.*s': this offset in an initializer with a library's address is not supported", (int)imp.syms[w.sym].name.size(), imp.syms[w.sym].name.data());
    add(w.va, 0, w.sym | (u64)w.addend << 24, true);
  }
  msort(fixes, [](const Fix& a, const Fix& b) { return a.seg < b.seg || (a.seg == b.seg && a.off < b.off); });
  for (u32 i = 0; i < fixes.n; i++) {
    u32 nextDelta = 0;
    if (i + 1 < fixes.n && fixes[i + 1].seg == fixes[i].seg && fixes[i + 1].off / 0x4000 == fixes[i].off / 0x4000) {
      u64 diff = fixes[i + 1].off - fixes[i].off;
      if (diff & 3)
        fatal("internal: unaligned Mach-O data relocation");
      nextDelta = (u32)(diff >> 2);
    }
    if (fixes[i].target >= (fixes[i].bind ? (1ull << 32) : (1ull << 36)))
      fatal("mach-o chained fixup target out of range");
    u64 encoded = (u64)fixes[i].bind << 63 | (u64)nextDelta << 51 | fixes[i].target;
    setN(dataBuf.p + fixes[i].bufOff, encoded, 8, false);
  }

  struct Info {
    u32 seg = ~0u, first = 0, count = 0, off = 0, size = 0;
  };
  Info infos[2];
  u32 ni = 0;
  for (u32 seg : {constSeg, dataSeg}) {
    if (seg == ~0u || (ni && infos[0].seg == seg))
      continue;
    Info& in = infos[ni++];
    in.seg = seg;
    in.first = fixes.n;
    for (u32 k = 0; k < fixes.n; k++) {
      if (fixes[k].seg != seg)
        continue;
      if (in.first == fixes.n)
        in.first = k;
      in.count++;
    }
  }

  // dyld_chained_fixups_header (28 bytes, padded to 32)
  const u32 page = 0x4000, startsOff = 32;
  u32 segHeaderSz = (u32)alignUp(4 + segCount * 4, 4), infosSize = 0;
  for (Info& in : infos) {
    if (!in.count)
      continue;
    in.off = segHeaderSz + infosSize;
    u32 pages = (u32)(fixes[in.first + in.count - 1].off / page) + 1;
    in.size = (u32)alignUp(22 + pages * 2, 4);
    infosSize += in.size;
  }
  u32 importsOff = (u32)alignUp(startsOff + segHeaderSz + infosSize, 4);
  u32 symbolsOff = importsOff + imp.syms.n * 4;

  put32le(out, 0);           // fixups_version
  put32le(out, startsOff);   // starts_offset
  put32le(out, importsOff);  // imports_offset
  put32le(out, symbolsOff);  // symbols_offset
  put32le(out, imp.syms.n);  // imports_count
  put32le(out, 1);           // DYLD_CHAINED_IMPORT
  put32le(out, 0);           // symbols_format
  put32le(out, 0);           // pad to 32

  // dyld_chained_starts_in_image
  put32le(out, segCount);
  for (u32 i = 0; i < segCount; i++) {
    u32 off = 0;
    for (const Info& in : infos)
      if (in.seg == i)
        off = in.off;
    put32le(out, off);
  }
  for (const Info& in : infos) {
    if (!in.count)
      continue;
    Vec<u16> pageStarts;
    u32 pages = (u32)(fixes[in.first + in.count - 1].off / page) + 1;
    pageStarts.assign(pages, (u16)0xffff);
    for (u32 k = in.first; k < in.first + in.count; k++) {
      u32 pg = (u32)(fixes[k].off / page);
      if (pageStarts[pg] == 0xffff)
        pageStarts[pg] = (u16)(fixes[k].off % page);
    }
    // dyld_chained_starts_in_segment
    put32le(out, in.size);
    put16le(out, (u16)page);
    put16le(out, 6);  // DYLD_CHAINED_PTR_64_OFFSET
    put64le(out, (in.seg == dataSeg ? L.dataVA : L.relroVA) - base);
    put32le(out, 0);  // max_valid_pointer
    put16le(out, (u16)pageStarts.n);
    for (u16 ps : pageStarts)
      put16le(out, ps);
    while (out.n % 4)
      out.push((u8)0);
  }
  // the imports (library, the name's place) and the names, the first one empty
  Vec<u8> pool;
  pool.push((u8)0);
  for (const MachoImports::Import& i : imp.syms)
    put32le(out, i.lib | putImportName(pool, i.name) << 9);
  appendBytes(out, pool.p, pool.n);
  while (out.n % 8)
    out.push((u8)0);
}

// Builds ad-hoc SHA-256 CS_SuperBlob + CS_CodeDirectory covering img[0..codeLimit)
void buildCodeSignature(Vec<u8>& sig, const u8* img, u32 codeLimit, u64 execSegLimit, bool isExec, const char* ident) {
  u32 identLen = (u32)strlen(ident) + 1;
  u32 nSlots = (codeLimit + 4095) / 4096;
  u32 cdHeaderSz = 88;
  u32 hashOff = cdHeaderSz + identLen;
  u32 cdLen = hashOff + nSlots * 32;
  u32 totalLen = 20 + cdLen;

  // CS_SuperBlob
  put32be(sig, 0xfade0cc0u);  // CSMAGIC_EMBEDDED_SIGNATURE
  put32be(sig, totalLen);
  put32be(sig, 1);  // count
  put32be(sig, 0);  // CSSLOT_CODEDIRECTORY
  put32be(sig, 20);

  // CS_CodeDirectory (version 0x20400)
  put32be(sig, 0xfade0c02u);  // CSMAGIC_CODEDIRECTORY
  put32be(sig, cdLen);
  put32be(sig, 0x20400u);  // CS_SUPPORTSEXECSEG
  put32be(sig, 0x20002u);  // CS_ADHOC | CS_LINKER_SIGNED
  put32be(sig, hashOff);
  put32be(sig, cdHeaderSz);
  put32be(sig, 0);       // nSpecialSlots
  put32be(sig, nSlots);  // nCodeSlots
  put32be(sig, codeLimit);
  sig.push((u8)32);  // hashSize (SHA-256)
  sig.push((u8)2);   // hashType (CS_HASHTYPE_SHA256)
  sig.push((u8)0);   // platform
  sig.push((u8)12);  // pageSize (log2 4096)
  put32be(sig, 0);   // spare2
  put32be(sig, 0);   // scatterOffset
  put32be(sig, 0);   // teamOffset
  put32be(sig, 0);   // spare3
  put64be(sig, 0);   // codeLimit64
  put64be(sig, 0);   // execSegBase
  put64be(sig, execSegLimit);
  put64be(sig, isExec ? 1ull : 0ull);  // CS_EXECSEG_MAIN_BINARY

  appendBytes(sig, (const u8*)ident, identLen);
  for (u32 i = 0; i < nSlots; i++) {
    u32 off = i * 4096;
    u32 n = codeLimit - off < 4096 ? codeLimit - off : 4096;
    u8 digest[32];
    sha256(img + off, n, digest);
    appendBytes(sig, digest, 32);
  }
}

u32 codeSigSize(u32 codeLimit, const char* ident) {
  u32 identLen = (u32)strlen(ident) + 1;
  u32 nSlots = (codeLimit + 4095) / 4096;
  return 20 + 88 + identLen + nSlots * 32;
}

const char* baseName(const char* path) {
  const char* s = strrchr(path, '/');
  return s ? s + 1 : path;
}

// Shared builder for MH_EXECUTE (isExec = true) and MH_DYLIB (isExec = false)
RIVR_NOINLINE bool writeMachoImage(const char* path, Obj& o, ObjTarget& T, u64 base, bool isExec, const char* soname, bool debug,
                                   const Vec<const char*>& needed) {
  if (!needed.n)
    checkDefined(o, T);
  const bool x64 = T.elfMachine == 62;
  const u64 page = machoPage(o, T);  // 0x4000 (arm64) or 0x1000 (x86-64)
  const char* ident = baseName(path);
  MachoImports imp;
  imp.libs.push(MACHO_LIBC);
  for (std::string_view n : needed)
    if (n != MACHO_LIBC)
      imp.libs.push(n);
  imp.addCalled(o, 0, 8);
  // calls of undefined functions jump through stubs behind the code
  const u32 stubAt = (u32)alignUp(o.text.n, 16), stubSize = pltStubSize(T);
  Vec<u32> stubs, stubOf;  // their symbols; a symbol's stub + 1
  auto stub = [&](u8 skind, u32 sym) {
    if (skind != RS_FUNC || o.funcs[sym].emitted)
      return;
    const u32 i = imp.addUndef(o.funcs[sym].name);
    if (i >= stubOf.n)
      stubOf.resize(i + 1);
    if (!stubOf[i]) {
      stubs.push(i);
      stubOf[i] = stubs.n;
    }
    o.funcs[sym].off = stubAt + (stubOf[i] - 1) * stubSize;
  };
  for (const Reloc& r : o.relocs)
    stub(r.skind, r.sym);
  for (const DataReloc& r : o.dataRelocs)
    if (importWord(o, r))
      imp.addUndef(r.skind == RS_FUNC ? o.funcs[r.sym].name : o.dataName[r.sym]);
    else
      stub(r.skind, r.sym);
  if (stubs.n)
    o.text.resize(stubAt + stubs.n * stubSize);
  if (o.tlvs.n) {
    StrBuf fn;
    imp.add(S(fn.put(imp.libs[0]).put("!").put(TLV_FUNCTION).intern()));
  }
  const bool hasConst = o.relro.n;
  const bool hasInit = o.data.n || imp.syms.n;
  const bool hasData = hasConst || hasInit || o.bss || o.tdata.n || o.tbss;
  const bool hasWritable = hasInit || o.bss || o.tdata.n || o.tbss;
  bool hasRo = o.rodata.n != 0;

  // Compute load commands size first; reserve space for __DWARF so -g never shifts textOff
  u32 ncmds = 0;
  u32 cmdsSize = 0;
  u32 segCount = 0;
  u32 constSegIdx = ~0u, dataSegIdx = ~0u;
  if (isExec) {
    ncmds++;
    cmdsSize += 72;  // __PAGEZERO
    segCount++;
  }
  u32 textNsects = 1 + (hasRo ? 1 : 0);
  ncmds++;
  cmdsSize += 72 + textNsects * 80;  // __TEXT
  segCount++;
  SectNos sects;
  sects.add(hasRo, Global::RODATA);
  sects.add(hasConst, Global::RELRO);
  sects.add(hasInit, Global::DATA);
  sects.add(o.tlvs.n, Global::TLV);
  sects.add(o.tdata.n, Global::TDATA);
  sects.add(o.tbss, Global::TBSS);
  sects.add(o.bss, Global::BSS);
  u32 dataNsects = sects.n - textNsects - (hasConst ? 1 : 0);
  if (hasConst) {
    constSegIdx = segCount;
    ncmds++;
    cmdsSize += 72 + 80;  // __DATA_CONST
    segCount++;
  }
  if (hasWritable) {
    dataSegIdx = segCount;
    ncmds++;
    cmdsSize += 72 + dataNsects * 80;  // __DATA
    segCount++;
  }
  ncmds++;
  cmdsSize += 72;  // __LINKEDIT
  segCount++;

  // arm64: LC_DYLD_CHAINED_FIXUPS + LC_DYLD_EXPORTS_TRIE (2 cmds, 32 B)
  // x86-64: LC_DYLD_INFO_ONLY (1 cmd, 48 B, works on macOS 10.14+)
  // plus LC_SYMTAB, LC_DYSYMTAB, LC_UUID, LC_BUILD_VERSION, LC_CODE_SIGNATURE
  ncmds += x64 ? 6 : 7;
  cmdsSize += (x64 ? 48 : 32) + 24 + 80 + 24 + 24 + 16;
  // LC_LOAD_DYLIB
  ncmds += imp.libs.n;
  for (std::string_view l : imp.libs)
    cmdsSize += (u32)alignUp(24 + l.size() + 1, 8);
  if (isExec) {
    // LC_LOAD_DYLINKER (/usr/lib/dyld: 32 bytes) + LC_MAIN (24 bytes)
    ncmds += 2;
    cmdsSize += 32 + 24;
  } else {
    // LC_ID_DYLIB
    u32 idSz = (u32)alignUp(24 + strlen(soname) + 1, 8);
    ncmds++;
    cmdsSize += idSz;
  }

  MachoAligns al = machoAligns(o);
  u64 textOff = alignUp(32 + cmdsSize + 72 + DS_COUNT * 80, std::max<u64>(0x1000, al.text));
  u64 roOff = alignUp(textOff + o.text.n, al.ro);
  Layout L;
  Vec<u8> esyms;
  if (o.ehSyms >= 0)
    buildSyms(esyms, o, T, L);
  u64 symsOff = alignUp(roOff + o.rodata.n, 8);
  u64 textSegSize = alignUp(symsOff + esyms.n, page);

  L.textVA = base + textOff;
  L.roVA = base + roOff;
  L.relroVA = base + textSegSize;
  L.dataVA = hasConst ? alignUp(L.relroVA + o.relro.n, page) : L.relroVA;
  L.iatVA = alignUp(L.dataVA + o.data.n, 8);
  L.bssVA = alignUp(layoutTlv(o, L, imp.syms.n ? L.iatVA + imp.syms.n * 8 : L.dataVA + o.data.n), al.bss);
  L.loadVA = L.roVA;
  link(o, T, L);
  for (u32 k = 0; k < imp.syms.n; k++)
    imp.words.push(MachoImports::Word{L.iatVA + k * 8, k, 0});
  for (const DataReloc& r : o.dataRelocs)
    if (importWord(o, r))
      imp.words.push(MachoImports::Word{sectAddr(L, r.sect) + r.off, imp.addUndef(r.skind == RS_FUNC ? o.funcs[r.sym].name : o.dataName[r.sym]), r.addend});
  for (u32 k = 0; k < o.tlvs.n; k++)
    imp.words.push(MachoImports::Word{L.tlvVA + k * TLV_SIZE, imp.syms.n - 1, 0});  // TLV_FUNCTION
  msort(imp.words, [](const MachoImports::Word& a, const MachoImports::Word& b) { return a.sym < b.sym; });
  Vec<u8> stubCode;
  for (u32 k = 0; k < stubs.n; k++)
    emitPltStub(stubCode, T, L.textVA + stubAt + k * stubSize, L.iatVA + stubs[k] * 8);
  if (stubs.n)
    memcpy(o.text.p + stubAt, stubCode.p, stubCode.n);
  if (o.ehSyms >= 0) {
    buildSyms(esyms, o, T, L);
    setN(&o.relro[(u32)o.ehSyms], base + symsOff, 8, false);
  }

  Vec<DebugSection> dsecs;
  u32 dwarfNsects = 0;
  if (debug) {
    buildDwarf(o, T, L, dsecs);
    for (u32 k = 0; k < dsecs.n; k++)
      if (dsecs[k].data.n)
        dwarfNsects++;
  }
  bool hasDwarf = dwarfNsects != 0;
  if (hasDwarf) {
    ncmds++;
    cmdsSize += 72 + dwarfNsects * 80;  // __DWARF
    segCount++;
  }

  // Assemble both data segments so chained fixups can patch them in place.
  Vec<u8> dataBuf;
  if (hasData)
    mergeMachoData(o, dataBuf, L.dataVA - L.relroVA);
  if (imp.syms.n)
    padTo(dataBuf, L.iatVA + imp.syms.n * 8 - L.relroVA);
  const u64 dataStart = L.dataVA - L.relroVA;
  if (hasWritable)
    padTo(dataBuf, dataStart);
  const u64 dataSize = hasWritable ? dataBuf.n - dataStart : 0;
  putTlvs(o, L, dataBuf, true);
  u64 constFileSize = hasConst ? alignUp(o.relro.n, page) : 0;
  u64 dataFileSize = hasWritable ? alignUp(dataBuf.n - dataStart, page) : 0;
  u64 dataVmSize = hasWritable ? alignUp((L.bssVA - L.dataVA) + o.bss, page) : 0;
  u64 dataFileOff = textSegSize + constFileSize;
  u64 dwarfFileOff = dataFileOff + dataFileSize;
  u64 dwarfVA = base + textSegSize + constFileSize + dataVmSize;
  Vec<MachSec> dwarfSecs;
  u64 dwarfRawSize = hasDwarf ? appendDwarfSecs(dsecs, dwarfVA, dwarfFileOff, dwarfSecs) : 0;
  u64 dwarfFileSize = hasDwarf ? alignUp(dwarfRawSize, page) : 0;
  u64 dwarfVmSize = dwarfFileSize;
  u64 linkeditOff = dwarfFileOff + dwarfFileSize;
  u64 linkeditVA = dwarfVA + dwarfVmSize;

  // Build __LINKEDIT blobs
  Vec<u8> fixups, binds, exports;
  if (x64) {
    buildRebaseOps(fixups, o, L, constSegIdx, dataSegIdx);
    buildBindOps(binds, o, L, imp, constSegIdx, dataSegIdx);
  } else
    buildChainedFixups(fixups, dataBuf, o, L, base, segCount, constSegIdx, dataSegIdx, imp, symsOff);

  Vec<u8> expNames;
  Vec<ExportSym> expSyms;
  if (!isExec) {
    for (u32 i = 0; i < o.funcs.n; i++)
      if (o.funcs[i].emitted && !o.funcs[i].local) {
        u32 o0 = putSymName(expNames, T, S(o.funcs[i].name));
        expSyms.push(ExportSym{o0, expNames.n - 1 - o0, L.textVA + o.funcs[i].off - base});
      }
    for (u32 i = 0; i < o.dataSec.n; i++)
      if (o.dataExport[i] && o.dataName[i] && o.dataSec[i] != Global::NONE) {
        u32 o0 = putSymName(expNames, T, S(o.dataName[i]));
        expSyms.push(ExportSym{o0, expNames.n - 1 - o0, sectAddr(L, o.dataSec[i]) + o.dataOff[i] - base});
      }
  }
  buildExportsTrie(exports, expNames, expSyms);

  // Build symbol table (locals first, then extdefs)
  Vec<u8> strtab;
  Vec<NList> locals, extdefs;
  buildMachoNLists(o, T, L, sects, false, strtab, locals, extdefs);
  while (strtab.n % 8)
    strtab.push((u8)0);

  u32 fixupsOff = (u32)linkeditOff;
  u32 bindsOff = fixupsOff + fixups.n, exportsOff = bindsOff + binds.n;
  u32 symOff = (u32)alignUp(exportsOff + exports.n, 8);
  u32 nsyms = locals.n + extdefs.n;
  u32 strOff = symOff + nsyms * 16;
  u32 sigOff = (u32)alignUp(strOff + strtab.n, 16);
  u32 sigSz = codeSigSize(sigOff, ident);
  u64 linkeditFileSize = (sigOff + sigSz) - linkeditOff;
  u64 linkeditVmSize = alignUp(linkeditFileSize, page);

  // Deterministic UUID from code/data
  u8 uuid[32];
  sha256(o.text.n ? o.text.p : (const u8*)"", o.text.n, uuid);

  bool hasWeak = false;
  for (const NList& s : extdefs)
    hasWeak |= (s.desc & N_WEAK_DEF) != 0;

  Vec<u8> img;
  putMachHdr(img, x64, isExec ? MH_EXECUTE : MH_DYLIB, ncmds, cmdsSize,
             (isExec ? (MH_NOUNDEFS | MH_DYLDLINK | MH_TWOLEVEL | MH_PIE)
                     : (MH_NOUNDEFS | MH_DYLDLINK | MH_TWOLEVEL | MH_NO_REEXPORTED_DYLIBS)) |
                 (hasWeak ? MH_WEAK_DEFINES : 0u) | (o.tlvs.n ? MH_HAS_TLV_DESCRIPTORS : 0u));

  // Load commands
  Vec<MachSec> emptySecs;
  if (isExec)
    putSegment(img, "__PAGEZERO", 0, base, 0, 0, 0, 0, emptySecs);

  Vec<MachSec> tSecs;
  tSecs.push(MachSec{"__text", "__TEXT", L.textVA, o.text.n, (u32)textOff, alignPow2(al.text), 0, 0,
                     S_ATTR_PURE_INSTRUCTIONS | S_ATTR_SOME_INSTRUCTIONS});
  if (hasRo)
    tSecs.push(MachSec{"__const", "__TEXT", L.roVA, o.rodata.n, (u32)roOff, alignPow2(al.ro), 0, 0, S_REGULAR});
  putSegment(img, "__TEXT", base, textSegSize, 0, textSegSize, 5, 5, tSecs);

  if (hasConst) {
    Vec<MachSec> cSecs;
    cSecs.push(MachSec{"__data_const", "__DATA_CONST", L.relroVA, o.relro.n, (u32)textSegSize, alignPow2(al.dataSec), 0, 0, S_REGULAR});
    putSegment(img, "__DATA_CONST", L.relroVA, constFileSize, textSegSize, constFileSize, 3, 3, cSecs, false, true, SG_READ_ONLY);
  }
  if (hasWritable) {
    Vec<MachSec> dSecs;
    if (dataSize)
      dSecs.push(MachSec{"__data", "__DATA", L.dataVA, dataSize, (u32)dataFileOff, alignPow2(al.dataSec), 0, 0, S_REGULAR});
    tlvSections(o, L, (u32)textSegSize, dSecs);
    if (o.bss)
      dSecs.push(MachSec{"__bss", "__DATA", L.bssVA, o.bss, 0, alignPow2(al.bss), 0, 0, S_ZEROFILL});
    putSegment(img, "__DATA", L.dataVA, dataVmSize, dataFileOff, dataFileSize, 3, 3, dSecs);
  }
  if (hasDwarf)
    putSegment(img, "__DWARF", dwarfVA, dwarfVmSize, dwarfFileOff, dwarfFileSize, 1, 1, dwarfSecs);
  putSegment(img, "__LINKEDIT", linkeditVA, linkeditVmSize, linkeditOff, linkeditFileSize, 1, 1, emptySecs);

  if (!isExec)
    putDylibCmd(img, LC_ID_DYLIB, soname, 0x00010000, 0x00010000);

  if (x64) {
    u32 w[] = {LC_DYLD_INFO_ONLY, 48, fixups.n ? fixupsOff : 0, fixups.n,
               binds.n ? bindsOff : 0, binds.n, 0, 0, 0, 0, exportsOff, exports.n};
    putWords(img, w);
  } else {
    u32 w[] = {LC_DYLD_CHAINED_FIXUPS, 16, fixupsOff, fixups.n,
               LC_DYLD_EXPORTS_TRIE, 16, exportsOff, exports.n};
    putWords(img, w);
  }
  putSymtabs(img, symOff, locals.n, extdefs.n, strOff, strtab.n);

  if (isExec)
    emitNamedCmd(img, LC_LOAD_DYLINKER, {12}, "/usr/lib/dyld", 8, false);
  {
    u32 w[] = {LC_UUID, 24};
    putWords(img, w);
    appendBytes(img, uuid, 16);
  }
  putBuildVersion(img, x64 ? 0x000a0e00u : 0x000e0000u);

  if (isExec) {
    u32 w[] = {LC_MAIN, 24};
    putWords(img, w);
    put64le(img, textOff + o.startOff);
    put64le(img, 0);
  }
  for (std::string_view l : imp.libs) {
    bool sys = l == MACHO_LIBC;
    putDylibCmd(img, LC_LOAD_DYLIB, l, sys ? 0x05470000 : 0, sys ? 0x00010000 : 0);
  }
  {
    u32 w[] = {LC_CODE_SIGNATURE, 16, sigOff, sigSz};
    putWords(img, w);
  }

  // Section payloads
  padTo(img, textOff);
  appendBytes(img, o.text.p, o.text.n);
  if (hasRo) {
    padTo(img, roOff);
    appendBytes(img, o.rodata.p, o.rodata.n);
  }
  if (esyms.n) {
    padTo(img, symsOff);
    appendBytes(img, esyms.p, esyms.n);
  }
  padTo(img, textSegSize);
  if (hasData) {
    appendBytes(img, dataBuf.p, dataBuf.n);
    padTo(img, dwarfFileOff);
  }
  if (hasDwarf) {
    for (u32 k = 0; k < dsecs.n; k++)
      if (dsecs[k].data.n)
        appendBytes(img, dsecs[k].data.p, dsecs[k].data.n);
    padTo(img, linkeditOff);
  }

  // __LINKEDIT payload
  appendBytes(img, fixups.p, fixups.n);
  appendBytes(img, binds.p, binds.n);
  appendBytes(img, exports.p, exports.n);
  putSymTable(img, symOff, locals, extdefs, strtab);
  padTo(img, sigOff);

  // Ad-hoc SHA-256 code signature covering img[0..sigOff)
  Vec<u8> sig;
  buildCodeSignature(sig, img.p, sigOff, textSegSize, isExec, ident);
  appendBytes(img, sig.p, sig.n);
  return writeFile(path, img, isExec);
}

// what the libraries of Mac OS X 10.4 and 10.5 look up in a program, the start
// of struct Libraries of lib/sys/ppc-macos.rv (at L.iatVA): argc, argv, the
// environment and the name; then two words dyld fills in (__dyld), then the
// symbol pointers
constexpr const char* PROG_WORDS[] = {"_NXArgc", "_NXArgv", "_environ", "___progname"};
constexpr u32 DYLD_WORDS = countof(PROG_WORDS) * 4, SYM_PTRS = DYLD_WORDS + 8;

// An executable for 32-bit PowerPC, started at LC_UNIXTHREAD's srr0: by the
// kernel, or by dyld where it calls functions of shared libraries
RIVR_NOINLINE bool writeMachoPpc(const char* path, Obj& o, ObjTarget& T, u64 base, bool debug) {
  const u64 page = machoPage(o, T);
  checkDefined(o, T);
  MachoAligns al = machoAligns(o);
  const bool dyn = o.imports.n;
  const bool hasRo = o.rodata.n, hasInit = o.relro.n || o.data.n || dyn, hasData = hasInit || o.bss;
  Vec<u8> names;
  MachoImports imp;
  Vec<NList> undefs;
  names.push((u8)0);
  if (dyn)
    for (const char* n : {"/usr/lib/libSystem.B.dylib!mach_init_routine", "/usr/lib/libSystem.B.dylib!_cthread_init_routine"})
      imp.add(n);
  imp.addCalled(o, SYM_PTRS, 4);
  for (const MachoImports::Import& i : imp.syms)
    undefs.push(NList{putImportName(names, i.name), N_UNDF | N_EXT, 0, (u16)(i.lib << 8), 0});
  const u32 impBytes = SYM_PTRS + undefs.n * 4;
  auto cmdSize = [](u32 head, std::string_view n) { return (u32)alignUp(head + n.size() + 1, 4); };
  const std::string_view dyld = "/usr/lib/dyld";
  u32 dynCmds = dyn ? 2 * 68 + 80 + cmdSize(12, dyld) : 0;
  for (std::string_view s : imp.libs)
    dynCmds += cmdSize(24, s);
  // the headers' size does not depend on the debug information
  const u32 threadWords = 4 + 40;  // PPC_THREAD_STATE: srr0, srr1, r0-r31, cr, xer, lr, ctr, mq, vrsave
  u64 textOff = alignUp(28 + 5 * 56 + (4 + DS_COUNT) * 68 + 24 + threadWords * 4 + dynCmds, al.text);
  u64 roOff = alignUp(textOff + o.text.n, al.ro);
  // the names of a backtrace: an ELF image whose size does not depend on the layout
  Layout L;
  Vec<u8> esyms;
  if (o.ehSyms >= 0)
    buildSyms(esyms, o, T, L);
  u64 symsOff = alignUp(roOff + o.rodata.n, 8);
  u64 textSize = alignUp(symsOff + esyms.n, page);
  L.textVA = base + textOff;
  L.roVA = L.loadVA = base + roOff;
  L.relroVA = base + textSize;
  L.dataVA = L.relroVA + (o.relro.n ? alignUp(o.relro.n, al.data) : 0);
  L.iatVA = alignUp(L.dataVA + o.data.n, 4);
  L.bssVA = alignUp(dyn ? L.iatVA + impBytes : L.dataVA + o.data.n, al.bss);
  link(o, T, L);
  if (o.ehSyms >= 0) {
    buildSyms(esyms, o, T, L);
    setN(&o.relro[(u32)o.ehSyms], base + symsOff, 4, true);
  }

  Vec<u8> data;
  mergeMachoData(o, data, L.dataVA - L.relroVA);
  if (dyn)
    padTo(data, L.iatVA + DYLD_WORDS - L.relroVA);
  const u32 initSize = data.n;
  if (dyn)
    padTo(data, L.iatVA + impBytes - L.relroVA);
  u64 dataSize = alignUp(data.n, page), dataMem = hasData ? alignUp(L.bssVA + o.bss - L.relroVA, page) : 0;
  Vec<MachSec> text, writable, dwarf;
  text.push(MachSec{"__text", "__TEXT", L.textVA, o.text.n, (u32)textOff, alignPow2(al.text), 0, 0,
                    S_ATTR_PURE_INSTRUCTIONS | S_ATTR_SOME_INSTRUCTIONS});
  if (hasRo)
    text.push(MachSec{"__const", "__TEXT", L.roVA, o.rodata.n, (u32)roOff, alignPow2(al.ro), 0, 0, S_REGULAR});
  if (hasInit)
    writable.push(MachSec{"__data", "__DATA", L.relroVA, initSize, (u32)textSize, alignPow2(al.dataSec), 0, 0, S_REGULAR});
  if (dyn) {
    writable.push(MachSec{"__dyld", "__DATA", L.iatVA + DYLD_WORDS, 8, (u32)textSize + initSize, 2, 0, 0, S_REGULAR});
    writable.push(MachSec{"__nl_symbol_ptr", "__DATA", L.iatVA + SYM_PTRS, undefs.n * 4, (u32)textSize + initSize + 8, 2, 0, 0,
                          S_NON_LAZY_SYMBOL_POINTERS});
  }
  if (o.bss)
    writable.push(MachSec{"__bss", "__DATA", L.bssVA, o.bss, 0, alignPow2(al.bss), 0, 0, S_ZEROFILL});
  Vec<DebugSection> dsecs;
  if (debug)
    buildDwarf(o, T, L, dsecs);
  u64 dwarfOff = textSize + dataSize, dwarfVA = L.relroVA + dataMem;
  u64 dwarfRaw = appendDwarfSecs(dsecs, dwarfVA, dwarfOff, dwarf);
  u64 dwarfSize = alignUp(dwarfRaw, page), linkOff = dwarfOff + dwarfSize;

  Vec<NList> locals, extdefs;
  SectNos sects;
  sects.add(hasRo, Global::RODATA);
  sects.add(hasInit, Global::DATA);
  const u8 dataSect = sects.of[Global::RELRO] = sects.of[Global::DATA];
  sects.n += 2 * dyn;
  sects.add(o.bss, Global::BSS);
  buildMachoNLists(o, T, L, sects, false, names, locals, extdefs);
  if (dyn) {
    for (u32 k = 0; k < countof(PROG_WORDS); k++)
      extdefs.push(NList{putZStr(names, PROG_WORDS[k]), N_SECT | N_EXT, dataSect, 0, L.iatVA + k * 4});
    // the libraries find the program's sections from its header
    extdefs.push(NList{putZStr(names, "__mh_execute_header"), N_ABS | N_EXT, 0, 0, base});
    // dyld searches them by halves
    msort(extdefs, [&](const NList& a, const NList& b) {
      return std::string_view((const char*)&names[a.strx]) < std::string_view((const char*)&names[b.strx]);
    });
  }
  const u32 nsyms = locals.n + extdefs.n + undefs.n;

  Vec<u8> cmds, img;
  u32 ncmds = 2;
  auto put = [&](Vec<u8>& b, u64 v) { putN(b, v, 4, true); };
  auto segment = [&](const char* name, u64 va, u64 mem, u64 off, u64 size, u32 prot, const Vec<MachSec>& secs) {
    ncmds++;
    putSegment(cmds, name, va, mem, off, size, prot ? 7u : 0u, prot, secs, true, false);
  };
  segment("__PAGEZERO", 0, page, 0, 0, 0, Vec<MachSec>());  // else mmap gives it out
  segment("__TEXT", base, textSize, 0, textSize, 5, text);
  if (hasData)
    segment("__DATA", L.relroVA, dataMem, textSize, dataSize, 3, writable);
  if (dwarf.n)
    segment("__DWARF", dwarfVA, dwarfSize, dwarfOff, dwarfSize, 1, dwarf);
  const u32 indirect = dyn ? undefs.n * 4 : 0;  // the pointers' symbols, by index
  u64 linkSize = nsyms * 12 + indirect + names.n;
  segment("__LINKEDIT", dwarfVA + dwarfSize, alignUp(linkSize, page), linkOff, linkSize, 1, Vec<MachSec>());
  for (u64 v : {(u64)LC_SYMTAB, (u64)24, linkOff, (u64)nsyms, linkOff + nsyms * 12 + indirect, (u64)names.n})
    put(cmds, v);
  if (dyn) {
    emitNamedCmd(cmds, LC_LOAD_DYLINKER, {12}, dyld, 4, true);
    ncmds++;
    for (std::string_view s : imp.libs) {
      emitNamedCmd(cmds, LC_LOAD_DYLIB, {24, 0, 0, 0}, s, 4, true);
      ncmds++;
    }
    ncmds++;
    for (u64 v : {(u64)LC_DYSYMTAB, (u64)80, (u64)0, (u64)locals.n, (u64)locals.n, (u64)extdefs.n, (u64)locals.n + extdefs.n,
                  (u64)undefs.n, (u64)0, (u64)0, (u64)0, (u64)0, (u64)0, (u64)0, linkOff + nsyms * 12, (u64)undefs.n,
                  (u64)0, (u64)0, (u64)0, (u64)0})
      put(cmds, v);
  }
  for (u32 v : {(u32)LC_UNIXTHREAD, threadWords * 4, 1u, 40u})
    put(cmds, v);
  // vrsave last: the kernel saves the vector registers it names
  for (u32 i = 0; i < 40; i++)
    put(cmds, i == 0 ? L.textVA + o.startOff : i == 39 ? ~0u
                                                       : 0);

  for (u32 v : {(u32)MH_MAGIC, (u32)CPU_TYPE_POWERPC, 0u, (u32)MH_EXECUTE, ncmds, cmds.n, (u32)(dyn ? MH_NOUNDEFS | MH_DYLDLINK | MH_TWOLEVEL : MH_NOUNDEFS)})
    put(img, v);
  appendBytes(img, cmds.p, cmds.n);
  if (img.n > textOff)
    fatal("internal: %u bytes of Mach-O headers", img.n);
  padTo(img, textOff);
  appendBytes(img, o.text.p, o.text.n);
  padTo(img, roOff);
  appendBytes(img, o.rodata.p, o.rodata.n);
  padTo(img, symsOff);
  appendBytes(img, esyms.p, esyms.n);
  padTo(img, textSize);
  appendBytes(img, data.p, data.n);
  padTo(img, dwarfOff);
  for (const DebugSection& d : dsecs)
    appendBytes(img, d.data.p, d.data.n);
  padTo(img, linkOff);
  for (const Vec<NList>* v : {&locals, &extdefs, &undefs})
    emitNLists(img, *v, true, false);
  for (u32 k = 0; k < undefs.n && dyn; k++)
    put(img, locals.n + extdefs.n + k);
  appendBytes(img, names.p, names.n);
  return writeFile(path, img, true);
}

}  // namespace

bool writeMachoExec(const char* path, Obj& o, ObjTarget& T, u64 base, bool debug, const Vec<const char*>& needed) {
  if (T.elfMachine == 20)
    return writeMachoPpc(path, o, T, base, debug);
  return writeMachoImage(path, o, T, base, true, nullptr, debug, needed);
}

bool writeMachoShared(const char* path, Obj& o, ObjTarget& T, const char* soname, bool debug, const Vec<const char*>& needed) {
  return writeMachoImage(path, o, T, 0, false, soname, debug, needed);
}

// a name of the section attribute: segment,section[,type[,attributes]]
static MachSec ownMachSec(const OwnSection& x) {
  static constexpr struct {
    std::string_view name;
    u32 flags;
  } kinds[] = {{"regular", S_REGULAR}, {"mod_init_funcs", S_MOD_INIT_FUNC_POINTERS}, {"mod_term_funcs", S_MOD_TERM_FUNC_POINTERS}, {"interposing", S_INTERPOSING}, {"pure_instructions", S_ATTR_PURE_INSTRUCTIONS}, {"no_dead_strip", S_ATTR_NO_DEAD_STRIP}};
  std::string_view parts[4], rest = S(x.name);
  u32 n = 0;
  for (size_t c = 0; n < 4 && c != std::string_view::npos; n++) {
    c = rest.find(',');
    parts[n] = rest.substr(0, c);
    rest = c == std::string_view::npos ? std::string_view() : rest.substr(c + 1);
  }
  bool ok = n > 1 && rest.empty();
  for (u32 k = 0; k < 2; k++)
    ok &= !parts[k].empty() && parts[k].size() <= 16;
  // (ld wants the attribute of all code)
  u32 flags = x.kind == Global::NONE ? S_ATTR_PURE_INSTRUCTIONS | S_ATTR_SOME_INSTRUCTIONS : S_REGULAR;
  for (u32 k = 2; k < n; k++) {
    const auto *end = kinds + countof(kinds), *f = std::find_if(kinds, end, [&](auto& f) { return f.name == parts[k]; });
    ok &= f != end;
    flags |= ok ? f->flags : 0;
  }
  if (!ok)
    fatal("section '%s': not a Mach-O 'segment,section'", S(x.name));
  auto name = [](std::string_view s) { return S(::strtab.intern(s)); };
  return MachSec{name(parts[1]), name(parts[0]), x.va, x.size, 0, alignPow2(x.align), 0, 0, flags};
}

bool writeMachoObject(const char* path, Obj& o, ObjTarget& T, bool debug) {
  if (T.elfMachine == 20)
    fatal("target '%s': relocatable objects are not supported yet", T.name);
  const bool x64 = T.elfMachine == 62;
  bool hasRo = o.rodata.n != 0;
  bool hasData = o.relro.n || o.data.n;
  bool hasBss = o.bss != 0;

  MachoAligns al = machoAligns(o);

  // Assemble merged __DATA,__data (relro + data)
  Vec<u8> dataBuf;
  u64 dataOffInSeg = 0;
  if (hasData) {
    dataOffInSeg = o.relro.n ? alignUp(o.relro.n, al.data) : 0;
    mergeMachoData(o, dataBuf, dataOffInSeg);
  }

  // Assign 1-based section numbers
  SectNos sects;
  sects.add(hasRo, Global::RODATA);
  sects.add(hasData, Global::DATA);
  sects.of[Global::RELRO] = sects.of[Global::DATA];
  sects.add(o.initFn >= 0, Global::INITS);
  sects.add(o.tlvs.n, Global::TLV);
  sects.add(o.tdata.n, Global::TDATA);
  sects.add(o.tbss, Global::TBSS);
  sects.add(hasBss, Global::BSS);
  u32 nsects = sects.n;
  OwnSections own;
  ownSections(o, false, own);
  for (OwnSection& x : own.secs)
    x.number = ++nsects;
  if (nsects + DS_COUNT > 255)
    fatal("%u sections: a Mach-O object has at most 255", nsects);

  // Virtual addresses in the single unnamed MH_OBJECT segment
  u64 textVA = 0;
  u64 roVA = alignUp(o.text.n, al.ro);
  u64 dataVA = alignUp(roVA + o.rodata.n, al.dataSec);
  const u64 dataSize = dataBuf.n;
  u64 initVA = 0;
  if (o.initFn >= 0) {
    padTo(dataBuf, alignUp(dataBuf.n, 8));
    initVA = dataVA + dataBuf.n;
    put64le(dataBuf, 0);
  }

  Layout L;
  L.textVA = textVA;
  L.roVA = roVA;
  L.relroVA = dataVA;
  L.dataVA = dataVA + dataOffInSeg;
  const u64 bssVA = L.bssVA = alignUp(layoutTlv(o, L, dataVA + dataBuf.n), al.bss);
  putTlvs(o, L, dataBuf, false);
  L.loadVA = roVA;
  u64 vmCursor = hasBss ? bssVA + o.bss : std::max(dataVA + dataBuf.n, L.tbssVA + o.tbss);
  for (OwnSection& x : own.secs) {
    x.va = alignUp(vmCursor, x.align);
    vmCursor = x.va + x.size;
  }
  Vec<DebugSection> dsecs;
  if (debug) {
    buildDwarf(o, T, L, dsecs);
    for (u32 k = 0; k < dsecs.n; k++)
      if (dsecs[k].data.n)
        ++nsects;
  }

  // Build symbol table: locals, extdefs, then undefs (so LC_DYSYMTAB ranges are exact)
  Vec<u8> strtab;
  Vec<NList> locals, extdefs, undefs;
  Vec<u32> funcSym, dataSym, impSym;  // temporary: (kind << 30) | idx (0 local, 1 extdef, 2 undef); ~0u unset
  buildMachoNLists(o, T, L, sects, true, strtab, locals, extdefs, own, &funcSym, &dataSym);
  impSym.assign(o.imports.n, ~0u);
  Vec<u32> undefByName;  // Sym -> 1 + index in undefs
  auto internUndefSym = [&](::Sym name) -> u32 {
    if (undefByName.n <= name)
      undefByName.resize(name + 1);
    if (!undefByName[name]) {
      u32 nm = putSymName(strtab, T, S(name));
      undefByName[name] = undefs.n + 1;
      undefs.push(NList{nm, (u8)(N_UNDF | N_EXT), 0, 0, 0});
    }
    return 0x80000000u | (undefByName[name] - 1);
  };
  Vec<u32> weakDefs;  // by name: 1 + the symbol of a weak definition, which the other uses here are of
  auto weakDef = [&](::Sym name, u32 sym) {
    if (weakDefs.n <= name)
      weakDefs.resize(name + 1);
    weakDefs[name] = sym + 1;
  };
  for (u32 i = 0; i < o.funcs.n; i++)
    if (o.funcs[i].emitted && o.funcs[i].weak && !o.funcs[i].local)
      weakDef(o.funcs[i].name, funcSym[i]);
  for (u32 g = 0; g < o.dataSec.n; g++)
    if (o.dataSec[g] != Global::NONE && o.dataExport[g] == 2)
      weakDef(o.dataName[g], dataSym[g]);
  auto ensureUndef = [&](u8 skind, u32 sym) {
    if (skind == RS_IMPORT) {
      if (sym >= o.imports.n || impSym[sym] != ~0u)
        return;
      std::string_view n = S(o.imports[sym]);
      size_t bang = n.find('!');
      StrBuf fn;
      fn.put(bang == std::string_view::npos ? n : svSub(n, bang + 1));
      impSym[sym] = internUndefSym(fn.intern());
      return;
    }
    bool fn = skind == RS_FUNC;
    if (fn ? o.funcs[sym].emitted || funcSym[sym] != ~0u
           : skind != RS_DATA || o.dataSec[sym] != Global::NONE || dataSym[sym] != ~0u)
      return;
    ::Sym name = fn ? o.funcs[sym].name : o.dataName[sym];
    (fn ? funcSym : dataSym)[sym] = name < weakDefs.n && weakDefs[name] ? weakDefs[name] - 1 : internUndefSym(name);
  };
  for (const Reloc& r : o.relocs)
    ensureUndef(r.skind, r.sym);
  for (const DataReloc& r : o.dataRelocs)
    ensureUndef(r.skind, r.sym);
  const u32 tlvFn = o.tlvs.n ? (internUndefSym(::strtab.intern(TLV_FUNCTION)) & 0x3fffffffu) : 0;
  while (strtab.n % 8)
    strtab.push((u8)0);

  auto symIdx = [&](u8 skind, u32 sym) -> u32 {
    if (skind != RS_FUNC && skind != RS_DATA && skind != RS_IMPORT)
      fatal("internal: unsupported Mach-O relocation symbol kind %u", skind);
    u32 raw = skind == RS_FUNC ? funcSym[sym] : skind == RS_IMPORT ? impSym[sym]
                                                                   : dataSym[sym];
    u32 kind = raw >> 30, idx = raw & 0x3fffffffu;
    return kind == 2 ? locals.n + extdefs.n + idx : kind == 1 ? locals.n + idx
                                                              : idx;
  };

  // Build Mach-O relocations for __text, __data, and __DWARF
  struct MRel {
    u32 addr, bits;
  };
  auto mkRel = [](u32 addr, u32 symnum, u32 pcrel, u32 len, u32 ext, u32 type) -> MRel {
    return MRel{addr, (symnum & 0xffffffu) | (pcrel << 24) | (len << 25) | (ext << 27) | (type << 28)};
  };
  Vec<MRel> textRels, dataRels, initRels, tlvRels, tdataRels;
  Vec<MRel> dbgRels[DS_COUNT];
  Vec<Vec<MRel>> ownRels;
  ownRels.resize(own.secs.n);
  auto pushAddend = [&](Vec<MRel>& textRels, u32 off, i64 add) {
    if (!add)
      return;
    if (add < -(1ll << 23) || add >= (1ll << 23))
      fatal("arm64 mach-o relocation addend out of range");
    textRels.push(mkRel(off, (u32)add & 0xffffffu, 0, 2, 0, ARM64_RELOC_ADDEND));
  };
  auto isTlv = [&](const Reloc& r) { return r.skind == RS_DATA && o.ir->globals[r.sym].sect == Global::TLV; };
  for (const Reloc& r : o.relocs) {
    u32 s = symIdx(r.skind, r.sym);
    const OwnSpan* x = own.find(Global::NONE, r.off);
    Vec<MRel>& rels = x ? ownRels[x->sect] : textRels;
    const u32 off = x ? (u32)(r.off - x->from + x->at) : r.off;
    if (x64) {
      i64 add = r.addend + 4;
      u32 rtype;
      if (r.skind == RS_IMPORT && r.kind == x86::REL_PC32) {
        rtype = X86_64_RELOC_GOT;
      } else if (r.kind == x86::REL_CALL32) {
        rtype = X86_64_RELOC_BRANCH;
      } else if (r.kind == x86::REL_GOTPCREL) {
        rtype = isTlv(r) ? X86_64_RELOC_TLV : X86_64_RELOC_GOT_LOAD;
      } else if (r.kind >= x86::REL_PC32 && r.kind <= x86::REL_PC32_5) {
        u32 tail = r.kind - x86::REL_PC32;
        // the addend counts the immediate's bytes also where the type names them
        rtype = tail == 1 ? X86_64_RELOC_SIGNED_1 : tail == 2 ? X86_64_RELOC_SIGNED_2
                                                : tail == 4   ? X86_64_RELOC_SIGNED_4
                                                              : X86_64_RELOC_SIGNED;
      } else {
        fatal("internal: unsupported x86-64 mach-o relocation kind %u", r.kind);
      }
      if (add < INT32_MIN || add > INT32_MAX)
        fatal("x86-64 mach-o relocation addend out of range");
      setN(&(x ? own.secs[x->sect].bytes : o.text)[off], (u64)(u32)add, 4, false);
      rels.push(mkRel(off, s, 1, 2, 1, rtype));
    } else if (r.kind == arm::REL_CALL26 || r.kind == arm::REL_JUMP26) {
      rels.push(mkRel(off, s, 1, 2, 1, ARM64_RELOC_BRANCH26));
    } else if (r.kind == arm::REL_ADRP || r.kind >= arm::REL_LO12) {
      bool got = r.skind == RS_IMPORT;
      pushAddend(rels, off, r.addend);
      rels.push(mkRel(off, s, r.kind == arm::REL_ADRP ? 1 : 0, 2, 1,
                      r.kind == arm::REL_ADRP ? (got ? ARM64_RELOC_GOT_LOAD_PAGE21 : ARM64_RELOC_PAGE21)
                                              : (got ? ARM64_RELOC_GOT_LOAD_PAGEOFF12 : ARM64_RELOC_PAGEOFF12)));
    } else {
      // the address of the page or of the word in it; the second type is the first's plus one
      u32 page = r.kind != arm::REL_ADRP_GOT ? ARM64_RELOC_PAGE21 : isTlv(r) ? ARM64_RELOC_TLVP_LOAD_PAGE21
                                                                             : ARM64_RELOC_GOT_LOAD_PAGE21;
      pushAddend(rels, off, r.addend);
      rels.push(mkRel(off, s, 1, 2, 1, page));
      pushAddend(rels, off + 4, r.addend);
      rels.push(mkRel(off + 4, s, 0, 2, 1, page + 1));
    }
  }
  for (const DataReloc& r : o.dataRelocs) {
    if (const OwnSpan* x = own.find(r.sect, r.off)) {
      const u64 at = r.off - x->from + x->at;
      setN(&own.secs[x->sect].bytes[(u32)at], (u64)r.addend, 8, false);
      ownRels[x->sect].push(mkRel((u32)at, symIdx(r.skind, r.sym), 0, 3, 1, ARM64_RELOC_UNSIGNED));
      continue;
    }
    const u64 at = sectAddr(L, r.sect) + r.off;
    const bool tdata = r.sect == Global::TDATA;
    setN(dataBuf.p + (at - dataVA), (u64)r.addend, 8, false);
    (tdata ? tdataRels : dataRels).push(mkRel((u32)(at - (tdata ? L.tdataVA : dataVA)), symIdx(r.skind, r.sym), 0, 3, 1, ARM64_RELOC_UNSIGNED));
  }
  if (o.initFn >= 0)
    initRels.push(mkRel(0, symIdx(RS_FUNC, (u32)o.initFn), 0, 3, 1, ARM64_RELOC_UNSIGNED));
  for (u32 k = 0; k < o.tlvs.n; k++) {
    tlvRels.push(mkRel(k * TLV_SIZE, locals.n + extdefs.n + tlvFn, 0, 3, 1, ARM64_RELOC_UNSIGNED));
    tlvRels.push(mkRel(k * TLV_SIZE + 16, symIdx(RS_DATA, o.tlvs[k]), 0, 3, 1, ARM64_RELOC_UNSIGNED));
  }
  for (u32 k = 0; k < dsecs.n; k++) {
    if (!dsecs[k].data.n)
      continue;
    for (const DwarfFix& fix : dsecs[k].fixes) {
      if (fix.target < DS_COUNT)
        continue;
      u32 msect = fix.target == DS_TEXT ? 1 : sects.of[fix.target - DS_RODATA];
      if (const OwnSpan* x = own.find(fix.target == DS_TEXT ? (u8)Global::NONE : (u8)(fix.target - DS_RODATA), (u64)fix.addend)) {
        const OwnSection& to = own.secs[x->sect];
        msect = to.number;
        setN(&dsecs[k].data[fix.off], to.va + (u64)fix.addend - x->from + x->at, fix.size, false);
      }
      dbgRels[k].push(mkRel(fix.off, msect, 0, fix.size == 8 ? 3u : 2u, 0, ARM64_RELOC_UNSIGNED));
    }
  }

  // Load commands: LC_SEGMENT_64 + LC_BUILD_VERSION + LC_SYMTAB + LC_DYSYMTAB
  u32 segCmdSz = 72 + nsects * 80;
  u32 cmdsSize = segCmdSz + 24 + 24 + 80;
  u32 fileBase = (u32)alignUp(32 + cmdsSize, std::max(std::max(al.text, al.ro), std::max<u64>(al.dataSec, o.tlsAlign)));
  u32 textOff = fileBase;
  u32 roOff = (u32)(fileBase + roVA);
  u32 dataOff = (u32)(fileBase + dataVA);
  u64 fileCursor = dataVA + dataBuf.n;
  Vec<MachSec> ownSecs;
  for (const OwnSection& x : own.secs) {
    MachSec& to = ownSecs.add();
    to = ownMachSec(x);
    fileCursor = alignUp(fileCursor, x.align);
    to.offset = (u32)(fileBase + fileCursor);
    fileCursor += x.size;
  }
  u64 dbgVA[DS_COUNT] = {};
  u32 dbgOff[DS_COUNT] = {};
  for (u32 k = 0; k < dsecs.n; k++) {
    if (!dsecs[k].data.n)
      continue;
    dbgVA[k] = vmCursor;
    dbgOff[k] = (u32)(fileBase + fileCursor);
    vmCursor += dsecs[k].data.n;
    fileCursor += dsecs[k].data.n;
  }
  u32 segFileSize = (u32)fileCursor;
  u64 segVmSize = vmCursor;

  u32 relStart = (u32)alignUp(fileBase + segFileSize, 8);
  u32 relCursor = relStart;
  u32 textRelOff = textRels.n ? relCursor : 0;
  relCursor += textRels.n * 8;
  u32 dataRelOff = dataRels.n ? relCursor : 0;
  relCursor += dataRels.n * 8;
  const u32 initRelOff = relCursor, tlvRelOff = initRelOff + initRels.n * 8, tdataRelOff = tlvRelOff + tlvRels.n * 8;
  relCursor = tdataRelOff + tdataRels.n * 8;
  u32 dbgRelOff[DS_COUNT] = {};
  for (u32 k = 0; k < dsecs.n; k++) {
    if (!dsecs[k].data.n)
      continue;
    dbgRelOff[k] = dbgRels[k].n ? relCursor : 0;
    relCursor += dbgRels[k].n * 8;
  }
  for (u32 k = 0; k < ownSecs.n; k++) {
    ownSecs[k].reloff = ownRels[k].n ? relCursor : 0;
    ownSecs[k].nreloc = ownRels[k].n;
    relCursor += ownRels[k].n * 8;
  }
  u32 symOff = (u32)alignUp(relCursor, 8);
  u32 nsyms = locals.n + extdefs.n + undefs.n;
  u32 strOff = symOff + nsyms * 16;

  bool hasWeak = false;
  for (const NList& s : extdefs)
    hasWeak |= (s.desc & N_WEAK_DEF) != 0;

  Vec<u8> img;
  putMachHdr(img, x64, MH_OBJECT, 4, cmdsSize, hasWeak ? MH_WEAK_DEFINES : 0u);

  Vec<MachSec> secs;
  secs.push(MachSec{"__text", "__TEXT", textVA, o.text.n, textOff, alignPow2(al.text), textRelOff, textRels.n,
                    S_ATTR_PURE_INSTRUCTIONS | S_ATTR_SOME_INSTRUCTIONS});
  if (hasRo)
    secs.push(MachSec{"__const", "__TEXT", roVA, o.rodata.n, roOff, alignPow2(al.ro), 0, 0, S_REGULAR});
  if (hasData)
    secs.push(MachSec{"__data", "__DATA", dataVA, dataSize, dataOff, alignPow2(al.dataSec), dataRelOff, dataRels.n, S_REGULAR});
  if (o.initFn >= 0)
    secs.push(MachSec{"__mod_init_func", "__DATA", initVA, 8, (u32)(fileBase + initVA), 3, initRelOff, initRels.n, S_MOD_INIT_FUNC_POINTERS});
  const u32 tlvFirst = secs.n;
  tlvSections(o, L, dataOff, secs);
  if (o.tlvs.n)
    secs[tlvFirst].reloff = tlvRelOff, secs[tlvFirst].nreloc = tlvRels.n;
  if (tdataRels.n)
    secs[tlvFirst + 1].reloff = tdataRelOff, secs[tlvFirst + 1].nreloc = tdataRels.n;
  if (hasBss)
    secs.push(MachSec{"__bss", "__DATA", bssVA, o.bss, 0, alignPow2(al.bss), 0, 0, S_ZEROFILL});
  for (const MachSec& x : ownSecs)
    secs.push(x);
  for (u32 k = 0; k < dsecs.n; k++)
    if (dsecs[k].data.n)
      secs.push(MachSec{dwarfSectNames[k], "__DWARF", dbgVA[k], dsecs[k].data.n, dbgOff[k], 0, dbgRelOff[k], dbgRels[k].n, S_ATTR_DEBUG});
  putSegment(img, "", 0, segVmSize, fileBase, segFileSize, 7, 7, secs);

  putBuildVersion(img, x64 ? 0x000a0e00u : 0x000e0000u);
  putSymtabs(img, symOff, locals.n, extdefs.n, strOff, strtab.n, undefs.n);

  padTo(img, textOff);
  appendBytes(img, o.text.p, o.text.n);
  if (hasRo) {
    padTo(img, roOff);
    appendBytes(img, o.rodata.p, o.rodata.n);
  }
  if (dataBuf.n) {
    padTo(img, dataOff);
    appendBytes(img, dataBuf.p, dataBuf.n);
  }
  for (u32 k = 0; k < ownSecs.n; k++) {
    padTo(img, ownSecs[k].offset);
    appendBytes(img, own.secs[k].bytes);
  }
  for (u32 k = 0; k < dsecs.n; k++)
    if (dsecs[k].data.n) {
      padTo(img, dbgOff[k]);
      appendBytes(img, dsecs[k].data.p, dsecs[k].data.n);
    }
  padTo(img, relStart);
  auto putRels = [&](const Vec<MRel>& rels) {
    for (const MRel& r : rels) {
      put32le(img, r.addr);
      put32le(img, r.bits);
    }
  };
  for (const Vec<MRel>* rels : {&textRels, &dataRels, &initRels, &tlvRels, &tdataRels})
    putRels(*rels);
  for (const Vec<MRel>& rels : dbgRels)
    putRels(rels);
  for (const Vec<MRel>& rels : ownRels)
    putRels(rels);
  putSymTable(img, symOff, locals, extdefs, strtab, &undefs);
  return writeFile(path, img, false);
}
